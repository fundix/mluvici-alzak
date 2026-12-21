#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "audio_sink.h"
#include "esp_err.h"
#include "sdkconfig.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    AUDIO_FORMAT_WAV,
    AUDIO_FORMAT_MP3,
} audio_format_t;

#define AUDIO_CLIP_NAME_MAX 48 /* characters kept of audio_clip_t.name (same as a sound id) */
#define AUDIO_CLIP_PATH_MAX 80 /* longest audio_clip_t.path */

/**
 * A clip to play, from memory or from a file.
 * audio_engine_play() copies name and path, so those strings may be freed when it returns.
 *  - Memory: path is NULL; data and len hold a WAV or MP3 (format) that must stay valid until
 *    the clip has finished.
 *  - File: path names an MP3 file (e.g. on LittleFS); format, data and len are ignored. The audio
 *    task streams it through a 4 KiB window and never holds the whole file in RAM.
 */
typedef struct {
    const char *name;            /* label for logs and on_done; may be NULL; longer names are cut */
    audio_format_t format;
    const uint8_t *data;
    size_t len;
    const char *path;            /* 1..AUDIO_CLIP_PATH_MAX characters, or NULL */
} audio_clip_t;

typedef enum {
    AUDIO_ENGINE_IDLE,
    AUDIO_ENGINE_PLAYING,
} audio_engine_state_t;

/** How a clip handed to audio_engine_play() ended. */
typedef enum {
    AUDIO_ENGINE_COMPLETED, /* played to the end */
    AUDIO_ENGINE_STOPPED,   /* stopped, or dropped by audio_engine_stop() before it started */
    AUDIO_ENGINE_FAILED,    /* cannot be opened or decoded, read error, or output error */
} audio_engine_outcome_t;

typedef struct {
    uint32_t started;            /* clips that began to play */
    uint32_t completed;          /* clips played to the end */
    uint32_t stopped;            /* clips stopped, or dropped before they started */
    uint32_t failed;             /* clips that could not be opened or decoded, or were cut by an error */
    uint32_t rejected;           /* play requests refused because the engine was busy */
    uint32_t sink_errors;        /* output writes that failed or timed out (stalled I2S) */
    uint32_t underruns;          /* output ran dry while audio played (audible dropout) */
    esp_err_t last_error;
    uint32_t last_latency_us;    /* audio_engine_play() to the first frame handed to the output */
    uint32_t last_stop_us;       /* audio_engine_stop() to the faded-out last chunk handed to the output */
    uint32_t last_duration_ms;   /* first frame to the end of the trailing silence */
    uint32_t stack_free_min;     /* smallest free stack of the audio task, bytes */
} audio_engine_stats_t;

typedef struct {
    audio_sink_t *sink;          /* owned by the caller, written only by the audio task */
    uint8_t volume_pct;          /* 0-100 % of the calibrated maximum */
    uint8_t max_gain_pct;        /* calibrated maximum, 5-100 % of full scale */
    /**
     * Optional. Called once for every clip audio_engine_play() accepted, when it has ended:
     * name is the clip's name ("" if none), err is ESP_OK unless outcome is AUDIO_ENGINE_FAILED.
     * Runs in the audio task after the engine is idle again, so it may call audio_engine_play()
     * for the next clip. It must not block: the output waits for it.
     */
    void (*on_done)(const char *name, audio_engine_outcome_t outcome, esp_err_t err, void *ctx);
    void *done_ctx;
} audio_engine_config_t;

#define AUDIO_ENGINE_CONFIG_DEFAULT(sink_) {                \
    .sink = (sink_),                                        \
    .volume_pct = CONFIG_ALZAK_AUDIO_DEFAULT_VOLUME,        \
    .max_gain_pct = CONFIG_ALZAK_AUDIO_MAX_GAIN_PCT,        \
}

/** Starts the audio task, the single owner of the output. Call once. */
esp_err_t audio_engine_start(const audio_engine_config_t *cfg);

/**
 * Hands one clip to the audio task and returns at once; the waiting queue lives in the player.
 * ESP_ERR_INVALID_ARG for a clip without data or with a bad path, ESP_ERR_INVALID_STATE while
 * another clip plays or waits. Errors found later (missing file, bad MP3) end the clip with
 * AUDIO_ENGINE_FAILED.
 */
esp_err_t audio_engine_play(const audio_clip_t *clip);

/**
 * Stops the current clip with a short fade-out; a clip accepted but not started yet ends as
 * AUDIO_ENGINE_STOPPED without a sound. Does not wait. Safe from any task.
 */
void audio_engine_stop(void);

/**
 * Waits until every accepted clip has finished. Returns false on timeout.
 * on_done of the last clip may still be running when it returns.
 */
bool audio_engine_wait_idle(uint32_t timeout_ms);

audio_engine_state_t audio_engine_get_state(void);

void audio_engine_set_volume(uint8_t volume_pct);
uint8_t audio_engine_get_volume(void);

/** Runtime calibration of the maximum, not saved. Clamped to 5-100. */
void audio_engine_set_max_gain(uint8_t max_gain_pct);
uint8_t audio_engine_get_max_gain(void);

void audio_engine_get_stats(audio_engine_stats_t *out);

#ifdef __cplusplus
}
#endif
