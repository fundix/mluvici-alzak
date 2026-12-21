#include "audio_engine.h"

#include <inttypes.h>
#include <stdatomic.h>
#include <string.h>
#include "audio_dsp.h"
#include "audio_mp3.h"
#include "audio_stream.h"
#include "audio_wav.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "audio";

#define CHUNK_SAMPLES    256 /* 16 ms at 16 kHz */
#define WRITE_TIMEOUT_MS 200 /* a longer write means the output has stalled */
#define SAMPLES_PER_MS   (AUDIO_SAMPLE_RATE_HZ / 1000)
#define MIN_MAX_GAIN_PCT 5

typedef int (*audio_read_fn)(void *ctx, int16_t *out, size_t max_samples);

/* A queued clip. name and path are copies, so the caller's strings need not outlive play(). */
typedef struct {
    audio_format_t format;
    const uint8_t *data;
    size_t len;
    unsigned stop_gen;   /* audio_engine_stop() count when the clip was accepted */
    int64_t accepted_us;
    char name[AUDIO_CLIP_NAME_MAX + 1];
    char path[AUDIO_CLIP_PATH_MAX + 1]; /* "" for a clip in memory */
} play_cmd_t;

static struct {
    audio_sink_t *sink;
    QueueHandle_t queue;
    TaskHandle_t task;
    audio_mp3_reader_t *mp3;
    void (*on_done)(const char *name, audio_engine_outcome_t outcome, esp_err_t err, void *ctx);
    void *done_ctx;
    atomic_uint stop_gen;
    atomic_uint volume_pct;
    atomic_uint max_gain_pct;
    atomic_int state;
    portMUX_TYPE lock;   /* guards stats, accepted, finished and stop_req_us */
    int64_t stop_req_us; /* when audio_engine_stop() was last called */
    uint32_t accepted;
    uint32_t finished;
    audio_engine_stats_t stats;
    int16_t mono[2][CHUNK_SAMPLES];
    int16_t stereo[2 * CHUNK_SAMPLES];
} s_eng = {
    .lock = portMUX_INITIALIZER_UNLOCKED,
};

#define LOCK()   portENTER_CRITICAL(&s_eng.lock)
#define UNLOCK() portEXIT_CRITICAL(&s_eng.lock)

static const char *outcome_name(audio_engine_outcome_t outcome)
{
    switch (outcome) {
    case AUDIO_ENGINE_COMPLETED: return "completed";
    case AUDIO_ENGINE_STOPPED:   return "stopped";
    default:                     return "failed";
    }
}

static bool stop_requested(const play_cmd_t *cmd)
{
    return atomic_load(&s_eng.stop_gen) != cmd->stop_gen;
}

static int32_t current_gain(void)
{
    return audio_dsp_gain_q15(atomic_load(&s_eng.volume_pct), atomic_load(&s_eng.max_gain_pct));
}

/* Fills buf with up to max samples. Returns the count, 0 at the end, -1 if nothing could be read. */
static int read_full(audio_read_fn read, void *ctx, int16_t *buf, size_t max)
{
    size_t got = 0;
    while (got < max) {
        int n = read(ctx, buf + got, max - got);
        if (n < 0) {
            return got > 0 ? (int)got : -1; /* readers keep the error for the next call */
        }
        if (n == 0) {
            break;
        }
        got += (size_t)n;
    }
    return (int)got;
}

/* Opens the clip's reader. A file clip opens file, which the caller closes afterwards. */
static esp_err_t open_clip(const play_cmd_t *cmd, audio_wav_reader_t *wav, audio_file_stream_t *file,
                           audio_read_fn *read, void **ctx)
{
    if (cmd->path[0] != '\0') {
        *read = audio_mp3_read;
        *ctx = s_eng.mp3;
        esp_err_t err = audio_file_stream_open(file, cmd->path);
        if (err != ESP_OK) {
            return err;
        }
        return audio_mp3_open_stream(s_eng.mp3, audio_file_stream_read, file);
    }
    switch (cmd->format) {
    case AUDIO_FORMAT_WAV:
        *read = audio_wav_read;
        *ctx = wav;
        return audio_wav_open(wav, cmd->data, cmd->len);
    case AUDIO_FORMAT_MP3:
        *read = audio_mp3_read;
        *ctx = s_eng.mp3;
        return audio_mp3_open(s_eng.mp3, cmd->data, cmd->len);
    default:
        return ESP_ERR_NOT_SUPPORTED;
    }
}

static esp_err_t reader_error(audio_read_fn read)
{
    return read == audio_mp3_read ? audio_mp3_last_error(s_eng.mp3) : ESP_FAIL;
}

/* Pushes the last audio out of the output buffer; afterwards the output idles on zeros. */
static esp_err_t write_silence(audio_sink_t *sink)
{
    memset(s_eng.stereo, 0, sizeof(s_eng.stereo));
    size_t left = sink->flush_frames;
    while (left > 0) {
        size_t n = left < CHUNK_SAMPLES ? left : CHUNK_SAMPLES;
        esp_err_t err = sink->write(sink, s_eng.stereo, n, WRITE_TIMEOUT_MS);
        if (err != ESP_OK) {
            return err;
        }
        left -= n;
    }
    return ESP_OK;
}

static void record(audio_engine_outcome_t outcome, esp_err_t err, bool started, bool sink_error,
                   uint32_t latency_us, uint32_t duration_ms, uint32_t underruns)
{
    LOCK();
    audio_engine_stats_t *st = &s_eng.stats;
    if (started) {
        st->started++;
        st->last_latency_us = latency_us;
        st->last_duration_ms = duration_ms;
    }
    if (outcome == AUDIO_ENGINE_COMPLETED) {
        st->completed++;
    } else if (outcome == AUDIO_ENGINE_STOPPED) {
        st->stopped++;
    } else {
        st->failed++;
        st->last_error = err;
    }
    if (sink_error) {
        st->sink_errors++;
    }
    st->underruns += underruns;
    UNLOCK();
}

/* Plays one clip to the end, or until it is stopped or fails. Returns how it ended; *err says why it failed. */
static audio_engine_outcome_t play_clip(const play_cmd_t *cmd, esp_err_t *err_out)
{
    const char *name = cmd->name[0] != '\0' ? cmd->name : "clip";
    *err_out = ESP_OK;

    if (stop_requested(cmd)) {
        record(AUDIO_ENGINE_STOPPED, ESP_OK, false, false, 0, 0, 0);
        return AUDIO_ENGINE_STOPPED;
    }

    audio_wav_reader_t wav;
    audio_file_stream_t file = {.fd = -1};
    audio_read_fn read = NULL;
    void *ctx = NULL;
    esp_err_t result = open_clip(cmd, &wav, &file, &read, &ctx);
    if (result != ESP_OK) {
        audio_file_stream_close(&file);
        ESP_LOGW(TAG, "%s: cannot play: %s", name, esp_err_to_name(result));
        record(AUDIO_ENGINE_FAILED, result, false, false, 0, 0, 0);
        *err_out = result;
        return AUDIO_ENGINE_FAILED;
    }

    audio_sink_t *sink = s_eng.sink;
    const size_t fade = (size_t)CONFIG_ALZAK_AUDIO_FADE_MS * SAMPLES_PER_MS;
    const size_t stop_fade = (size_t)CONFIG_ALZAK_AUDIO_STOP_FADE_MS * SAMPLES_PER_MS;
    const uint32_t underruns_before = sink->underruns ? sink->underruns(sink) : 0;
    atomic_store(&s_eng.state, AUDIO_ENGINE_PLAYING);

    /* One chunk is held back, so the end of the clip can be faded out before it is written. */
    audio_dsp_state_t dsp;
    audio_dsp_begin(&dsp, fade, current_gain());
    int16_t *pending = s_eng.mono[0];
    int16_t *next = s_eng.mono[1];
    audio_engine_outcome_t outcome = AUDIO_ENGINE_COMPLETED;
    bool sink_error = false;
    int64_t first_us = 0;
    uint32_t latency_us = 0;

    int n_pending = read_full(read, ctx, pending, CHUNK_SAMPLES);
    if (n_pending < 0) {
        outcome = AUDIO_ENGINE_FAILED;
        result = reader_error(read);
    }

    while (n_pending > 0) {
        size_t fade_start = (size_t)n_pending;
        size_t fade_len = 0;
        bool last = false;
        int n_next = 0;

        if (stop_requested(cmd)) {
            fade_start = 0;
            fade_len = (size_t)n_pending < stop_fade ? (size_t)n_pending : stop_fade;
            last = true;
            outcome = AUDIO_ENGINE_STOPPED;
        } else {
            n_next = read_full(read, ctx, next, CHUNK_SAMPLES);
            if (n_next <= 0) {
                last = true;
                fade_len = (size_t)n_pending < fade ? (size_t)n_pending : fade;
                fade_start = (size_t)n_pending - fade_len;
                if (n_next < 0) {
                    outcome = AUDIO_ENGINE_FAILED;
                    result = reader_error(read);
                }
            }
        }

        audio_dsp_process(&dsp, pending, s_eng.stereo, (size_t)n_pending, current_gain(), fade_start, fade_len);
        esp_err_t err = sink->write(sink, s_eng.stereo, (size_t)n_pending, WRITE_TIMEOUT_MS);
        if (err != ESP_OK) {
            outcome = AUDIO_ENGINE_FAILED;
            result = err;
            sink_error = true;
            break;
        }
        if (first_us == 0) {
            first_us = esp_timer_get_time();
            latency_us = (uint32_t)(first_us - cmd->accepted_us);
            if (sink->set_playing) {
                sink->set_playing(sink, true);
            }
        }
        if (last && outcome == AUDIO_ENGINE_STOPPED) {
            /* The faded chunk is in the output buffer now; it is heard after what the DMA still holds. */
            const int64_t now = esp_timer_get_time();
            LOCK();
            s_eng.stats.last_stop_us = (uint32_t)(now - s_eng.stop_req_us);
            UNLOCK();
        }
        if (last) {
            break;
        }
        int16_t *tmp = pending;
        pending = next;
        next = tmp;
        n_pending = n_next;
    }

    if (!sink_error) {
        esp_err_t err = write_silence(sink);
        if (err != ESP_OK) {
            sink_error = true;
            if (outcome != AUDIO_ENGINE_FAILED) {
                outcome = AUDIO_ENGINE_FAILED;
                result = err;
            }
        }
    }
    if (sink->set_playing) {
        sink->set_playing(sink, false);
    }
    audio_file_stream_close(&file);

    const uint32_t duration_ms = first_us ? (uint32_t)((esp_timer_get_time() - first_us) / 1000) : 0;
    const uint32_t underruns = (sink->underruns ? sink->underruns(sink) : 0) - underruns_before;
    atomic_store(&s_eng.state, AUDIO_ENGINE_IDLE);
    record(outcome, result, true, sink_error, latency_us, duration_ms, underruns);

    ESP_LOGI(TAG, "%s: %s after %" PRIu32 " ms (latency %" PRIu32 " us, underruns %" PRIu32 "), "
                  "stack free %u B, heap free %u B, min %u B",
             name, outcome_name(outcome), duration_ms, latency_us, underruns,
             (unsigned)uxTaskGetStackHighWaterMark(NULL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
    if (outcome == AUDIO_ENGINE_FAILED) {
        ESP_LOGW(TAG, "%s: %s", name, esp_err_to_name(result));
        *err_out = result;
    }
    return outcome;
}

static void engine_task(void *arg)
{
    (void)arg;
    play_cmd_t cmd;
    for (;;) {
        if (xQueueReceive(s_eng.queue, &cmd, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        esp_err_t err;
        const audio_engine_outcome_t outcome = play_clip(&cmd, &err);
        const uint32_t stack_free = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
        LOCK();
        s_eng.stats.stack_free_min = stack_free;
        s_eng.finished++;
        UNLOCK();
        /* idle again: the callback may hand over the next clip */
        if (s_eng.on_done != NULL) {
            s_eng.on_done(cmd.name, outcome, err, s_eng.done_ctx);
        }
    }
}

static unsigned clamp_max_gain(unsigned pct)
{
    return pct < MIN_MAX_GAIN_PCT ? MIN_MAX_GAIN_PCT : (pct > 100 ? 100 : pct);
}

esp_err_t audio_engine_start(const audio_engine_config_t *cfg)
{
    if (cfg == NULL || cfg->sink == NULL || cfg->sink->write == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_eng.task != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    s_eng.mp3 = audio_mp3_reader_create();
    s_eng.queue = xQueueCreate(1, sizeof(play_cmd_t));
    if (s_eng.mp3 == NULL || s_eng.queue == NULL) {
        goto no_mem;
    }
    s_eng.sink = cfg->sink;
    s_eng.on_done = cfg->on_done;
    s_eng.done_ctx = cfg->done_ctx;
    atomic_store(&s_eng.volume_pct, cfg->volume_pct > 100 ? 100u : cfg->volume_pct);
    atomic_store(&s_eng.max_gain_pct, clamp_max_gain(cfg->max_gain_pct));
    atomic_store(&s_eng.state, AUDIO_ENGINE_IDLE);

#if CONFIG_FREERTOS_UNICORE
    const BaseType_t core = 0;
#else
    const BaseType_t core = CONFIG_ALZAK_AUDIO_TASK_CORE;
#endif
    if (xTaskCreatePinnedToCore(engine_task, "audio", CONFIG_ALZAK_AUDIO_TASK_STACK, NULL,
                                CONFIG_ALZAK_AUDIO_TASK_PRIORITY, &s_eng.task, core) != pdPASS) {
        s_eng.task = NULL;
        goto no_mem;
    }
    ESP_LOGI(TAG, "audio task on core %d: volume %u %% of max %u %% full scale",
             (int)core, atomic_load(&s_eng.volume_pct), atomic_load(&s_eng.max_gain_pct));
    return ESP_OK;

no_mem:
    if (s_eng.queue != NULL) {
        vQueueDelete(s_eng.queue);
        s_eng.queue = NULL;
    }
    audio_mp3_reader_destroy(s_eng.mp3);
    s_eng.mp3 = NULL;
    return ESP_ERR_NO_MEM;
}

esp_err_t audio_engine_play(const audio_clip_t *clip)
{
    if (s_eng.task == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (clip == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    play_cmd_t cmd = {
        .format = clip->format,
        .data = clip->data,
        .len = clip->len,
    };
    if (clip->path != NULL) {
        const size_t path_len = strnlen(clip->path, sizeof(cmd.path));
        if (path_len == 0 || path_len >= sizeof(cmd.path)) {
            return ESP_ERR_INVALID_ARG;
        }
        memcpy(cmd.path, clip->path, path_len);
        cmd.format = AUDIO_FORMAT_MP3;
        cmd.data = NULL;
        cmd.len = 0;
    } else if (clip->data == NULL || clip->len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (clip->name != NULL) {
        const size_t name_len = strnlen(clip->name, AUDIO_CLIP_NAME_MAX);
        memcpy(cmd.name, clip->name, name_len);
    }
    cmd.stop_gen = atomic_load(&s_eng.stop_gen);
    cmd.accepted_us = esp_timer_get_time();

    LOCK();
    const bool busy = s_eng.accepted != s_eng.finished;
    if (busy) {
        s_eng.stats.rejected++;
    } else {
        s_eng.accepted++;
    }
    UNLOCK();
    if (busy) {
        return ESP_ERR_INVALID_STATE;
    }

    if (xQueueSend(s_eng.queue, &cmd, 0) != pdTRUE) {
        LOCK();
        s_eng.accepted--;
        s_eng.stats.rejected++;
        UNLOCK();
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

void audio_engine_stop(void)
{
    if (s_eng.task == NULL) {
        return;
    }
    /* The audio task fades out the clip that plays and drops one that waits; both end as
       stopped and are reported through on_done from the audio task. */
    const int64_t now = esp_timer_get_time();
    LOCK();
    s_eng.stop_req_us = now;
    UNLOCK();
    atomic_fetch_add(&s_eng.stop_gen, 1);
}

bool audio_engine_wait_idle(uint32_t timeout_ms)
{
    const int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    for (;;) {
        LOCK();
        const bool idle = s_eng.accepted == s_eng.finished;
        UNLOCK();
        if (idle) {
            return true;
        }
        if (esp_timer_get_time() >= deadline) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

audio_engine_state_t audio_engine_get_state(void)
{
    return (audio_engine_state_t)atomic_load(&s_eng.state);
}

void audio_engine_set_volume(uint8_t volume_pct)
{
    atomic_store(&s_eng.volume_pct, volume_pct > 100 ? 100u : volume_pct);
}

uint8_t audio_engine_get_volume(void)
{
    return (uint8_t)atomic_load(&s_eng.volume_pct);
}

void audio_engine_set_max_gain(uint8_t max_gain_pct)
{
    atomic_store(&s_eng.max_gain_pct, clamp_max_gain(max_gain_pct));
}

uint8_t audio_engine_get_max_gain(void)
{
    return (uint8_t)atomic_load(&s_eng.max_gain_pct);
}

void audio_engine_get_stats(audio_engine_stats_t *out)
{
    if (out == NULL) {
        return;
    }
    LOCK();
    *out = s_eng.stats;
    UNLOCK();
}
