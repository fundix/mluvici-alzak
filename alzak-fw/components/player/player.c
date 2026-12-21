/*
 * Playback queue and rules (plan §5), see player.h. One mutex guards all state. The player
 * believes a clip plays from a successful ops->play() until player_clip_done() reports its end,
 * so it never has more than one clip in the engine.
 */
#include "player.h"

#include <string.h>
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "player";

#define COOLDOWN_SLOTS 16 /* completed ids remembered for their cooldown; the oldest goes first */
#define RANDOM_MAX     64 /* ids a random choice considers (the library holds up to 64 sounds) */

typedef char sound_id_t[PLAYER_ID_MAX + 1];

typedef struct {
    sound_id_t id;
    player_priority_t priority;
    uint32_t request_id;
} request_t;

typedef struct {
    sound_id_t id; /* "" if the slot is free */
    int64_t completed_ms;
} cooldown_t;

static struct {
    SemaphoreHandle_t lock;
    StaticSemaphore_t lock_buf;
    bool ready;
    player_ops_t ops;
    bool muted;
    bool maintenance;
    bool playing;               /* current was handed to the engine and has not been reported done */
    request_t current;
    request_t queue[PLAYER_QUEUE_MAX]; /* sorted: priority high first, then arrival */
    size_t queue_len;
    cooldown_t cooldown[COOLDOWN_SLOTS];
    sound_id_t last_started;    /* the random choice avoids it */
    sound_id_t last_completed;  /* player_play_last() repeats it */
    uint32_t next_request_id;
    sound_id_t candidates[RANDOM_MAX]; /* scratch of the random choice, used under the lock */
} s;

static void lock(void)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s.lock);
}

static void copy_id(sound_id_t dst, const char *src)
{
    const size_t n = strnlen(src, PLAYER_ID_MAX);
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static bool id_valid(const char *id)
{
    return id != NULL && id[0] != '\0' && strnlen(id, PLAYER_ID_MAX + 1) <= PLAYER_ID_MAX;
}

static int64_t now_ms(void)
{
    return s.ops.now_ms ? s.ops.now_ms(s.ops.ctx) : esp_timer_get_time() / 1000;
}

static uint32_t random_u32(void)
{
    return s.ops.random ? s.ops.random(s.ops.ctx) : esp_random();
}

static player_result_t result(player_status_t status)
{
    player_result_t r;
    memset(&r, 0, sizeof(r));
    r.status = status;
    return r;
}

/* True if id plays or waits. */
static bool in_use(const char *id)
{
    if (s.playing && strcmp(s.current.id, id) == 0) {
        return true;
    }
    for (size_t i = 0; i < s.queue_len; i++) {
        if (strcmp(s.queue[i].id, id) == 0) {
            return true;
        }
    }
    return false;
}

/* Milliseconds until id may play again after it completed, 0 if it may play now. */
static uint32_t cooldown_left(const char *id, int64_t now)
{
    for (size_t i = 0; i < COOLDOWN_SLOTS; i++) {
        if (s.cooldown[i].id[0] != '\0' && strcmp(s.cooldown[i].id, id) == 0) {
            int64_t elapsed = now - s.cooldown[i].completed_ms;
            if (elapsed < 0) {
                elapsed = 0; /* clock went backwards: count from now */
            }
            return elapsed < PLAYER_COOLDOWN_MS ? (uint32_t)(PLAYER_COOLDOWN_MS - elapsed) : 0;
        }
    }
    return 0;
}

static void cooldown_start(const char *id, int64_t now)
{
    size_t slot = COOLDOWN_SLOTS;
    size_t oldest = 0;
    for (size_t i = 0; i < COOLDOWN_SLOTS; i++) {
        const cooldown_t *c = &s.cooldown[i];
        if (c->id[0] != '\0' && strcmp(c->id, id) == 0) {
            slot = i; /* the same id again */
            break;
        }
        if (slot == COOLDOWN_SLOTS && (c->id[0] == '\0' || now - c->completed_ms >= PLAYER_COOLDOWN_MS)) {
            slot = i; /* free or expired; keep looking for the same id */
        }
        if (c->completed_ms < s.cooldown[oldest].completed_ms) {
            oldest = i;
        }
    }
    if (slot == COOLDOWN_SLOTS) {
        slot = oldest;
    }
    copy_id(s.cooldown[slot].id, id);
    s.cooldown[slot].completed_ms = now;
}

/* Hands waiting requests to the engine until one starts. Requests it refuses are dropped. */
static void start_next(void)
{
    while (!s.playing && s.queue_len > 0) {
        const request_t req = s.queue[0];
        s.queue_len--;
        memmove(&s.queue[0], &s.queue[1], s.queue_len * sizeof(request_t));
        const esp_err_t err = s.ops.play(req.id, s.ops.ctx);
        if (err == ESP_OK) {
            s.current = req;
            s.playing = true;
            copy_id(s.last_started, req.id);
            ESP_LOGD(TAG, "start %s (request %u)", req.id, (unsigned)req.request_id);
        } else {
            ESP_LOGW(TAG, "%s: cannot start (%s), request %u dropped", req.id, esp_err_to_name(err),
                     (unsigned)req.request_id);
        }
    }
}

/* Queues id behind the requests of the same or a higher priority and starts it if idle. */
static player_result_t enqueue(const char *id, player_priority_t priority)
{
    if (s.queue_len >= PLAYER_QUEUE_MAX) {
        player_result_t r = result(PLAYER_ERR_QUEUE_FULL);
        copy_id(r.id, id);
        return r;
    }
    request_t req = {.priority = priority, .request_id = s.next_request_id++};
    if (s.next_request_id == 0) {
        s.next_request_id = 1;
    }
    copy_id(req.id, id);

    size_t at = s.queue_len;
    while (at > 0 && s.queue[at - 1].priority < priority) {
        at--;
    }
    memmove(&s.queue[at + 1], &s.queue[at], (s.queue_len - at) * sizeof(request_t));
    s.queue[at] = req;
    s.queue_len++;
    ESP_LOGD(TAG, "queued %s (priority %d, request %u)", id, (int)priority, (unsigned)req.request_id);

    player_result_t r = result(PLAYER_QUEUED);
    r.request_id = req.request_id;
    copy_id(r.id, id);
    start_next();
    return r;
}

static player_priority_t checked_priority(player_priority_t priority)
{
    return (priority == PLAYER_PRIORITY_LOW || priority == PLAYER_PRIORITY_HIGH) ? priority : PLAYER_PRIORITY_NORMAL;
}

/* Refusals that apply to every request. PLAYER_QUEUED if none applies. */
static player_status_t blocked(void)
{
    if (s.maintenance) {
        return PLAYER_ERR_MAINTENANCE;
    }
    return s.muted ? PLAYER_ERR_MUTED : PLAYER_QUEUED;
}

/* Stops the clip and drops every waiting request. */
static void halt(void)
{
    s.queue_len = 0;
    if (s.playing) {
        s.ops.stop(s.ops.ctx);
    }
}

esp_err_t player_init(const player_ops_t *ops, bool muted)
{
    if (ops == NULL || ops->play == NULL || ops->stop == NULL || ops->exists == NULL || ops->list == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s.lock == NULL) {
        s.lock = xSemaphoreCreateMutexStatic(&s.lock_buf);
    }
    lock();
    s.ops = *ops;
    s.muted = muted;
    s.maintenance = false;
    s.playing = false;
    memset(&s.current, 0, sizeof(s.current));
    s.queue_len = 0;
    memset(s.cooldown, 0, sizeof(s.cooldown));
    s.last_started[0] = '\0';
    s.last_completed[0] = '\0';
    s.next_request_id = 1;
    s.ready = true;
    unlock();
    return ESP_OK;
}

player_result_t player_play_id(const char *id, player_priority_t priority)
{
    if (!s.ready) {
        return result(PLAYER_ERR_MAINTENANCE);
    }
    if (!id_valid(id)) {
        return result(PLAYER_ERR_NOT_FOUND);
    }
    priority = checked_priority(priority);
    lock();
    player_result_t r = result(blocked());
    copy_id(r.id, id);
    if (r.status == PLAYER_QUEUED) {
        if (!s.ops.exists(id, s.ops.ctx)) {
            r.status = PLAYER_ERR_NOT_FOUND;
        } else if (in_use(id)) {
            r.status = PLAYER_ERR_DUPLICATE;
        } else if ((r.retry_after_ms = cooldown_left(id, now_ms())) > 0) {
            r.status = PLAYER_ERR_COOLDOWN;
        } else {
            r = enqueue(id, priority);
        }
    }
    unlock();
    return r;
}

player_result_t player_play_category(const char *category, player_priority_t priority)
{
    if (!s.ready) {
        return result(PLAYER_ERR_MAINTENANCE);
    }
    priority = checked_priority(priority);
    if (category != NULL && category[0] == '\0') {
        category = NULL; /* the whole library */
    }
    lock();
    player_result_t r = result(blocked());
    if (r.status != PLAYER_QUEUED) {
        unlock();
        return r;
    }

    size_t n = s.ops.list(category, s.candidates, RANDOM_MAX, s.ops.ctx);
    if (n > RANDOM_MAX) {
        n = RANDOM_MAX;
    }
    const int64_t now = now_ms();
    size_t available = 0;
    bool last_available = false;
    uint32_t min_retry = 0;
    for (size_t i = 0; i < n; i++) {
        char *id = s.candidates[i];
        id[PLAYER_ID_MAX] = '\0';
        if (!id_valid(id) || in_use(id)) {
            id[0] = '\0';
            continue;
        }
        const uint32_t left = cooldown_left(id, now);
        if (left > 0) {
            if (min_retry == 0 || left < min_retry) {
                min_retry = left;
                copy_id(r.id, id);
            }
            id[0] = '\0';
            continue;
        }
        available++;
        last_available |= strcmp(id, s.last_started) == 0;
    }

    if (n == 0) {
        r.status = PLAYER_ERR_NOT_FOUND;
    } else if (available == 0) {
        r.status = min_retry > 0 ? PLAYER_ERR_COOLDOWN : PLAYER_ERR_DUPLICATE;
        r.retry_after_ms = min_retry;
        if (r.status == PLAYER_ERR_DUPLICATE) {
            r.id[0] = '\0';
        }
    } else {
        /* avoid repeating the last played id when another one is available */
        const bool skip_last = last_available && available > 1;
        size_t pick = random_u32() % (skip_last ? available - 1 : available);
        const char *chosen = NULL;
        for (size_t i = 0; i < n && chosen == NULL; i++) {
            const char *id = s.candidates[i];
            if (id[0] == '\0' || (skip_last && strcmp(id, s.last_started) == 0)) {
                continue;
            }
            if (pick == 0) {
                chosen = id;
            } else {
                pick--;
            }
        }
        r = enqueue(chosen, priority);
    }
    unlock();
    return r;
}

player_result_t player_play_last(player_priority_t priority)
{
    if (!s.ready) {
        return result(PLAYER_ERR_MAINTENANCE);
    }
    priority = checked_priority(priority);
    lock();
    player_result_t r = result(blocked());
    if (r.status == PLAYER_QUEUED) {
        copy_id(r.id, s.last_completed);
        if (s.last_completed[0] == '\0' || !s.ops.exists(s.last_completed, s.ops.ctx)) {
            r.status = PLAYER_ERR_NOT_FOUND;
        } else if (in_use(s.last_completed)) {
            r.status = PLAYER_ERR_DUPLICATE;
        } else {
            r = enqueue(s.last_completed, priority); /* skips the cooldown on purpose */
        }
    }
    unlock();
    return r;
}

void player_stop(void)
{
    if (!s.ready) {
        return;
    }
    lock();
    halt();
    unlock();
}

void player_set_muted(bool muted)
{
    if (!s.ready) {
        return;
    }
    lock();
    s.muted = muted;
    if (muted) {
        halt();
    }
    unlock();
}

bool player_is_muted(void)
{
    if (!s.ready) {
        return false;
    }
    lock();
    const bool muted = s.muted;
    unlock();
    return muted;
}

void player_set_maintenance(bool on)
{
    if (!s.ready) {
        return;
    }
    lock();
    s.maintenance = on;
    if (on) {
        halt();
    }
    unlock();
}

bool player_sound_in_use(const char *id)
{
    if (!s.ready || !id_valid(id)) {
        return false;
    }
    lock();
    const bool used = in_use(id);
    unlock();
    return used;
}

void player_clip_done(const char *sound_id, bool completed)
{
    if (!s.ready || sound_id == NULL) {
        return;
    }
    lock();
    if (!s.playing || strncmp(s.current.id, sound_id, sizeof(s.current.id)) != 0) {
        ESP_LOGD(TAG, "end of %s ignored: not the player's clip", sound_id);
        unlock();
        return;
    }
    s.playing = false;
    if (completed) {
        cooldown_start(s.current.id, now_ms());
        copy_id(s.last_completed, s.current.id);
    }
    start_next();
    unlock();
}

void player_get_info(player_info_t *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    if (!s.ready) {
        return;
    }
    lock();
    out->playing = s.playing;
    if (s.playing) {
        copy_id(out->current_id, s.current.id);
        out->current_request_id = s.current.request_id;
    }
    out->queue_len = (uint32_t)s.queue_len;
    copy_id(out->last_completed_id, s.last_completed);
    unlock();
}
