#pragma once

/*
 * Playback queue and rules (plan §5). One queue for the API, the web, the button and the keyboard.
 *  - At most PLAYER_QUEUE_MAX waiting requests plus the one that plays.
 *  - Priorities high > normal > low; arrival order within a priority.
 *  - A higher priority never interrupts the clip that plays.
 *  - The same id is refused while it waits or plays, and for PLAYER_COOLDOWN_MS after it completed.
 *    A clip that was stopped or failed starts no cooldown: it may be requested again at once.
 *  - Mute stops the clip, clears the queue and refuses new requests.
 *  - Stop works even with a full queue: it stops the clip and clears the queue.
 *  - Random choice picks an available id from the category and avoids the last played id if it can.
 *  - A request the engine refuses to start (ops->play fails) counts as finished: it is dropped and
 *    the next one starts. Nothing is retried.
 * Thread-safe. The player never touches I2S: it drives the audio engine through player_ops_t,
 * which also makes it testable with fakes. ops->play and ops->stop are called with the player's
 * lock held, so they must not call back into the player.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PLAYER_QUEUE_MAX   8
#define PLAYER_COOLDOWN_MS 10000
#define PLAYER_ID_MAX      48 /* same as STORAGE_ID_MAX */

typedef enum {
    PLAYER_PRIORITY_LOW,
    PLAYER_PRIORITY_NORMAL,
    PLAYER_PRIORITY_HIGH,
} player_priority_t;

typedef enum {
    PLAYER_QUEUED,          /* HTTP 202 */
    PLAYER_ERR_NOT_FOUND,   /* 404: unknown id, or no sound in the category */
    PLAYER_ERR_MUTED,       /* 409 */
    PLAYER_ERR_DUPLICATE,   /* 429: the same id waits or plays */
    PLAYER_ERR_COOLDOWN,    /* 429: the id completed less than PLAYER_COOLDOWN_MS ago, see retry_after_ms */
    PLAYER_ERR_QUEUE_FULL,  /* 429 */
    PLAYER_ERR_MAINTENANCE, /* 503: firmware update in progress */
} player_status_t;

typedef struct {
    player_status_t status;
    uint32_t request_id;         /* set for PLAYER_QUEUED, increases with every accepted request */
    char id[PLAYER_ID_MAX + 1];  /* the chosen id (also for category requests); "" if none */
    uint32_t retry_after_ms;     /* set for PLAYER_ERR_COOLDOWN */
} player_result_t;

/** What the player needs from the rest of the firmware. main wires the real ones, tests pass fakes. */
typedef struct {
    /** Starts playing sound_id now; the engine is idle. Must not block. */
    esp_err_t (*play)(const char *sound_id, void *ctx);
    /** Stops the clip that plays with a fade-out; the end is then reported by player_clip_done(). */
    void (*stop)(void *ctx);
    /** True if sound_id exists in the library. */
    bool (*exists)(const char *sound_id, void *ctx);
    /** Copies the ids of the sounds in category (all sounds if category is NULL) and returns how many. */
    size_t (*list)(const char *category, char (*ids)[PLAYER_ID_MAX + 1], size_t max, void *ctx);
    /** Monotonic time in milliseconds. */
    int64_t (*now_ms)(void *ctx);
    /** Random number for the random choice; NULL uses esp_random(). */
    uint32_t (*random)(void *ctx);
    void *ctx;
} player_ops_t;

/**
 * Starts the player with the stored mute state. ops is copied; play, stop, exists and list are
 * required (ESP_ERR_INVALID_ARG otherwise), now_ms NULL uses esp_timer. Call once at startup;
 * a later call resets the queue, cooldowns and history (used by the unit tests).
 * Before the first call every request is refused with PLAYER_ERR_MAINTENANCE.
 */
esp_err_t player_init(const player_ops_t *ops, bool muted);

/** Queues one sound by id. */
player_result_t player_play_id(const char *id, player_priority_t priority);

/** Queues a random sound from category, or from the whole library if category is NULL or "". */
player_result_t player_play_category(const char *category, player_priority_t priority);

/**
 * Repeats the last clip that completed (keyboard Enter, plan M2a). May skip the cooldown of that id,
 * but not mute, maintenance or the duplicate rule. PLAYER_ERR_NOT_FOUND if nothing completed yet.
 */
player_result_t player_play_last(player_priority_t priority);

/** Stops the clip that plays and clears the queue. */
void player_stop(void);

/** Mute on: stops, clears the queue and refuses requests. The caller persists the state. */
void player_set_muted(bool muted);
bool player_is_muted(void);

/** Maintenance on (firmware update): stops, clears the queue and refuses requests with PLAYER_ERR_MAINTENANCE. */
void player_set_maintenance(bool on);

/** True if id plays or waits in the queue (a sound in use must not be deleted). */
bool player_sound_in_use(const char *id);

/**
 * The engine finished the clip sound_id: completed, stopped or failed. Starts the next request.
 * Called by main from the audio engine's completion callback (audio task).
 * Ignored (logged at debug level) unless sound_id is the clip the player started, e.g. for a clip
 * the M0 console played directly through the engine.
 */
void player_clip_done(const char *sound_id, bool completed);

typedef struct {
    bool playing;
    char current_id[PLAYER_ID_MAX + 1];
    uint32_t current_request_id;
    uint32_t queue_len;
    char last_completed_id[PLAYER_ID_MAX + 1];
} player_info_t;

void player_get_info(player_info_t *out);

#ifdef __cplusplus
}
#endif
