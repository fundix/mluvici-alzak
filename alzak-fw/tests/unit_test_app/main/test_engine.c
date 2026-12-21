#include <inttypes.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio_engine.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "test_support.h"
#include "unity.h"

#define SOAK_PLAYS     100
#define STOP_FADE      (CONFIG_ALZAK_AUDIO_STOP_FADE_MS * 16)
#define FADE           (CONFIG_ALZAK_AUDIO_FADE_MS * 16)

/* RAM file system of test_audio_stream.c */
void test_memfs_mount(void);
void test_memfs_unmount(void);
void test_memfs_write(const char *path, const uint8_t *data, size_t len);

static test_sink_t s_sink;
static bool s_started;

/* ---- on_done recorder; the callback runs in the audio task ---- */

#define MAX_EVENTS 8

typedef struct {
    char name[AUDIO_CLIP_NAME_MAX + 1];
    audio_engine_outcome_t outcome;
    esp_err_t err;
} done_event_t;

static done_event_t s_events[MAX_EVENTS];
static atomic_int s_event_count;
static void (*volatile s_done_hook)(const char *name);
static void *volatile s_done_ctx;

/* No TEST_ASSERT here: it runs in the audio task. */
static void on_done(const char *name, audio_engine_outcome_t outcome, esp_err_t err, void *ctx)
{
    s_done_ctx = ctx;
    const int i = atomic_load(&s_event_count);
    if (i < MAX_EVENTS) {
        strlcpy(s_events[i].name, name, sizeof(s_events[i].name));
        s_events[i].outcome = outcome;
        s_events[i].err = err;
    }
    atomic_store(&s_event_count, i + 1);
    void (*hook)(const char *) = s_done_hook;
    if (hook != NULL) {
        hook(name);
    }
}

static void events_reset(void)
{
    s_done_hook = NULL;
    s_done_ctx = NULL;
    atomic_store(&s_event_count, 0);
    memset(s_events, 0, sizeof(s_events));
}

/* Waits until on_done has run count times since events_reset(). */
static void events_wait(int count)
{
    for (int i = 0; i < 1000 && atomic_load(&s_event_count) < count; i++) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    TEST_ASSERT_EQUAL(count, atomic_load(&s_event_count));
}

static void engine_setup(bool realtime)
{
    if (!s_started) {
        test_sink_init(&s_sink, 16000); /* capture up to 1 s */
        TEST_ASSERT_NOT_NULL(s_sink.frames);
        const audio_engine_config_t cfg = {
            .sink = &s_sink.base,
            .volume_pct = 100,
            .max_gain_pct = 100,
            .on_done = on_done,
            .done_ctx = &s_sink,
        };
        TEST_ASSERT_EQUAL(ESP_OK, audio_engine_start(&cfg));
        s_started = true;
    }
    TEST_ASSERT_TRUE(audio_engine_wait_idle(5000));
    audio_engine_set_volume(100);
    audio_engine_set_max_gain(100);
    test_sink_reset(&s_sink, realtime);
}

static audio_clip_t wav_clip(const uint8_t *data, size_t len)
{
    return (audio_clip_t){.name = "test.wav", .format = AUDIO_FORMAT_WAV, .data = data, .len = len};
}

static int16_t left(size_t frame)
{
    return s_sink.frames[2 * frame];
}

TEST_CASE("engine: clip fades in out and ends in silence", "[engine]")
{
    engine_setup(false);
    size_t len;
    uint8_t *wav = test_build_wav(1, 1, 16000, 16, 10000, 4000, &len); /* 0.25 s */
    audio_clip_t clip = wav_clip(wav, len);
    audio_engine_stats_t before, after;
    audio_engine_get_stats(&before);

    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&clip));
    TEST_ASSERT_TRUE(audio_engine_wait_idle(5000));
    audio_engine_get_stats(&after);

    TEST_ASSERT_EQUAL_UINT32(before.completed + 1, after.completed);
    TEST_ASSERT_EQUAL(4000 + s_sink.base.flush_frames, s_sink.total);
    TEST_ASSERT_EQUAL_INT16(0, left(0));
    TEST_ASSERT_INT_WITHIN(400, 5000, left(FADE / 2));
    TEST_ASSERT_INT_WITHIN(5, 10000, left(2000));
    TEST_ASSERT_INT_WITHIN(400, 5000, left(3999 - FADE / 2));
    TEST_ASSERT_EQUAL_INT16(0, left(3999));
    for (size_t i = 0; i < 4000; i++) {
        TEST_ASSERT_EQUAL_INT16(s_sink.frames[2 * i], s_sink.frames[2 * i + 1]);
    }
    TEST_ASSERT_EQUAL(3998, test_sink_last_nonzero(&s_sink));
    free(wav);
}

TEST_CASE("engine: volume scales output", "[engine]")
{
    engine_setup(false);
    audio_engine_set_volume(50);
    audio_engine_set_max_gain(50);
    size_t len;
    uint8_t *wav = test_build_wav(1, 1, 16000, 16, 10000, 4000, &len);
    audio_clip_t clip = wav_clip(wav, len);
    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&clip));
    TEST_ASSERT_TRUE(audio_engine_wait_idle(5000));
    TEST_ASSERT_INT_WITHIN(5, 2500, left(2000));
    free(wav);
}

TEST_CASE("engine: stop fades out quickly", "[engine]")
{
    engine_setup(true);
    size_t len;
    uint8_t *wav = test_build_wav(1, 1, 16000, 16, 10000, 16000, &len); /* 1 s */
    audio_clip_t clip = wav_clip(wav, len);
    audio_engine_stats_t before, after;
    audio_engine_get_stats(&before);

    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&clip));
    vTaskDelay(pdMS_TO_TICKS(200));
    TEST_ASSERT_EQUAL(AUDIO_ENGINE_PLAYING, audio_engine_get_state());
    audio_engine_stop();
    TEST_ASSERT_TRUE(audio_engine_wait_idle(2000));
    audio_engine_get_stats(&after);

    TEST_ASSERT_EQUAL_UINT32(before.stopped + 1, after.stopped);
    TEST_ASSERT_EQUAL(AUDIO_ENGINE_IDLE, audio_engine_get_state());
    long last = test_sink_last_nonzero(&s_sink);
    TEST_ASSERT_TRUE(last > 1000 && last < 8000); /* cut well before the end of the clip */
    long ramp_start = last;
    while (ramp_start > 0 && left((size_t)ramp_start - 1) < 9990) {
        ramp_start--;
    }
    TEST_ASSERT_TRUE(last - ramp_start <= STOP_FADE);
    free(wav);
}

TEST_CASE("engine: second play is refused while busy", "[engine]")
{
    engine_setup(true);
    size_t len;
    uint8_t *wav = test_build_wav(1, 1, 16000, 16, 1000, 16000, &len);
    audio_clip_t clip = wav_clip(wav, len);
    audio_engine_stats_t before, after;
    audio_engine_get_stats(&before);

    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&clip));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, audio_engine_play(&clip));
    audio_engine_stop();
    TEST_ASSERT_TRUE(audio_engine_wait_idle(2000));
    audio_engine_get_stats(&after);
    TEST_ASSERT_EQUAL_UINT32(before.rejected + 1, after.rejected);
    free(wav);
}

TEST_CASE("engine: stop while idle does not block next clip", "[engine]")
{
    engine_setup(false);
    audio_engine_stop();
    size_t len;
    uint8_t *wav = test_build_wav(1, 1, 16000, 16, 1000, 1000, &len);
    audio_clip_t clip = wav_clip(wav, len);
    audio_engine_stats_t before, after;
    audio_engine_get_stats(&before);
    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&clip));
    TEST_ASSERT_TRUE(audio_engine_wait_idle(2000));
    audio_engine_get_stats(&after);
    TEST_ASSERT_EQUAL_UINT32(before.completed + 1, after.completed);
    free(wav);
}

TEST_CASE("engine: bad clips fail without sound", "[engine]")
{
    engine_setup(false);
    uint8_t *noise = malloc(4096);
    test_fill_noise(noise, 4096, 99);
    audio_clip_t mp3 = {.name = "noise.mp3", .format = AUDIO_FORMAT_MP3, .data = noise, .len = 4096};
    size_t len;
    uint8_t *wav = test_build_wav(1, 1, 22050, 16, 1000, 1000, &len);
    audio_clip_t wrong_rate = wav_clip(wav, len);
    audio_engine_stats_t before, after;
    audio_engine_get_stats(&before);

    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&mp3));
    TEST_ASSERT_TRUE(audio_engine_wait_idle(2000));
    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&wrong_rate));
    TEST_ASSERT_TRUE(audio_engine_wait_idle(2000));
    audio_engine_get_stats(&after);

    TEST_ASSERT_EQUAL_UINT32(before.failed + 2, after.failed);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, after.last_error);
    TEST_ASSERT_EQUAL(0, s_sink.total);
    free(wav);
    free(noise);
}

TEST_CASE("engine: soak mp3 does not leak or stall", "[engine]")
{
    engine_setup(false);
    audio_clip_t clip = {
        .name = "test_phrase.mp3",
        .format = AUDIO_FORMAT_MP3,
        .data = test_phrase_mp3_start,
        .len = (size_t)(test_phrase_mp3_end - test_phrase_mp3_start),
    };
    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&clip)); /* warm-up */
    TEST_ASSERT_TRUE(audio_engine_wait_idle(10000));

    audio_engine_stats_t before, after;
    audio_engine_get_stats(&before);
    const size_t heap_before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    const int64_t t0 = esp_timer_get_time();
    for (int i = 0; i < SOAK_PLAYS; i++) {
        TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&clip));
        TEST_ASSERT_TRUE_MESSAGE(audio_engine_wait_idle(10000), "audio task stalled");
    }
    const int64_t ms = (esp_timer_get_time() - t0) / 1000;
    const size_t heap_after = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    audio_engine_get_stats(&after);

    printf("soak: %d plays in %" PRId64 " ms, heap %u -> %u B, audio stack free %" PRIu32 " B\n",
           SOAK_PLAYS, ms, (unsigned)heap_before, (unsigned)heap_after, after.stack_free_min);
    TEST_ASSERT_EQUAL_UINT32(before.completed + SOAK_PLAYS, after.completed);
    TEST_ASSERT_EQUAL_UINT32(before.failed, after.failed);
    TEST_ASSERT_EQUAL_UINT32(before.sink_errors, after.sink_errors);
    TEST_ASSERT_TRUE(heap_after >= heap_before);
    TEST_ASSERT_TRUE(after.stack_free_min >= 2048);
}

/* ---- Completion callback ---- */

static void assert_event(int i, const char *name, audio_engine_outcome_t outcome)
{
    TEST_ASSERT_EQUAL_STRING(name, s_events[i].name);
    TEST_ASSERT_EQUAL(outcome, s_events[i].outcome);
    if (outcome != AUDIO_ENGINE_FAILED) {
        TEST_ASSERT_EQUAL(ESP_OK, s_events[i].err);
    } else {
        TEST_ASSERT_NOT_EQUAL(ESP_OK, s_events[i].err);
    }
}

TEST_CASE("engine: on_done reports each clip once", "[engine]")
{
    engine_setup(true);
    events_reset();
    size_t len;
    uint8_t *wav = test_build_wav(1, 1, 16000, 16, 1000, 16000, &len); /* 1 s */
    uint8_t *noise = malloc(4096);
    TEST_ASSERT_NOT_NULL(noise);
    test_fill_noise(noise, 4096, 5);
    char name[64];

    /* completed; the name is copied, so the caller's buffer may change at once */
    strlcpy(name, "done_clip", sizeof(name));
    audio_clip_t clip = {.name = name, .format = AUDIO_FORMAT_WAV, .data = wav, .len = 3200};
    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&clip));
    strlcpy(name, "overwritten", sizeof(name));
    events_wait(1);
    assert_event(0, "done_clip", AUDIO_ENGINE_COMPLETED);
    TEST_ASSERT_EQUAL_PTR(&s_sink, s_done_ctx);

    /* stopped */
    clip = (audio_clip_t){.name = "long", .format = AUDIO_FORMAT_WAV, .data = wav, .len = len};
    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&clip));
    vTaskDelay(pdMS_TO_TICKS(100));
    audio_engine_stop();
    events_wait(2);
    assert_event(1, "long", AUDIO_ENGINE_STOPPED);

    /* failed, with the reason; a name longer than a sound id is cut */
    clip = (audio_clip_t){.name = "a_name_longer_than_forty_eight_characters_is_cut_here",
                          .format = AUDIO_FORMAT_MP3, .data = noise, .len = 4096};
    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&clip));
    events_wait(3);
    assert_event(2, "a_name_longer_than_forty_eight_characters_is_cut", AUDIO_ENGINE_FAILED);

    /* no name */
    clip = (audio_clip_t){.format = AUDIO_FORMAT_WAV, .data = wav, .len = 320};
    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&clip));
    events_wait(4);
    assert_event(3, "", AUDIO_ENGINE_COMPLETED);

    vTaskDelay(pdMS_TO_TICKS(50));
    TEST_ASSERT_EQUAL(4, atomic_load(&s_event_count)); /* once per clip */
    free(noise);
    free(wav);
}

static uint8_t *s_chain_wav;
static size_t s_chain_len;
static volatile esp_err_t s_chain_err;

/* on_done hook: starts the next clip from the audio task, or starts one and stops it at once. */
static void chain_hook(const char *name)
{
    audio_clip_t next = {.format = AUDIO_FORMAT_WAV, .data = s_chain_wav, .len = s_chain_len};
    if (strcmp(name, "first") == 0) {
        next.name = "second";
        s_chain_err = audio_engine_play(&next);
    } else if (strcmp(name, "third") == 0) {
        next.name = "dropped";
        s_chain_err = audio_engine_play(&next);
        audio_engine_stop(); /* "dropped" waits in the queue: it must end without a sound */
    }
}

TEST_CASE("engine: on_done may start the next clip", "[engine]")
{
    engine_setup(false);
    events_reset();
    s_chain_wav = test_build_wav(1, 1, 16000, 16, 1000, 1000, &s_chain_len);
    s_chain_err = ESP_FAIL;
    s_done_hook = chain_hook;
    audio_engine_stats_t before, after;
    audio_engine_get_stats(&before);

    const audio_clip_t first = {.name = "first", .format = AUDIO_FORMAT_WAV, .data = s_chain_wav, .len = s_chain_len};
    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&first));
    events_wait(2);
    TEST_ASSERT_EQUAL(ESP_OK, s_chain_err);
    assert_event(0, "first", AUDIO_ENGINE_COMPLETED);
    assert_event(1, "second", AUDIO_ENGINE_COMPLETED);
    TEST_ASSERT_EQUAL(2 * (1000 + s_sink.base.flush_frames), s_sink.total);

    s_chain_err = ESP_FAIL;
    const size_t total_before = s_sink.total;
    const audio_clip_t third = {.name = "third", .format = AUDIO_FORMAT_WAV, .data = s_chain_wav, .len = s_chain_len};
    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&third));
    events_wait(4);
    TEST_ASSERT_EQUAL(ESP_OK, s_chain_err);
    assert_event(2, "third", AUDIO_ENGINE_COMPLETED);
    assert_event(3, "dropped", AUDIO_ENGINE_STOPPED);
    TEST_ASSERT_EQUAL(total_before + 1000 + s_sink.base.flush_frames, s_sink.total); /* nothing of "dropped" */
    TEST_ASSERT_TRUE(audio_engine_wait_idle(1000));

    audio_engine_get_stats(&after);
    TEST_ASSERT_EQUAL_UINT32(before.started + 3, after.started);
    TEST_ASSERT_EQUAL_UINT32(before.completed + 3, after.completed);
    TEST_ASSERT_EQUAL_UINT32(before.stopped + 1, after.stopped);
    s_done_hook = NULL;
    free(s_chain_wav);
}

/* ---- Clips streamed from a file ---- */

/* FNV-1a over the captured frames */
static uint32_t capture_hash(void)
{
    const size_t n = s_sink.total < s_sink.capacity ? s_sink.total : s_sink.capacity;
    const uint8_t *p = (const uint8_t *)s_sink.frames;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n * 2 * sizeof(int16_t); i++) {
        h = (h ^ p[i]) * 16777619u;
    }
    return h;
}

TEST_CASE("engine: plays an mp3 streamed from a file", "[engine]")
{
    engine_setup(false);
    events_reset();
    test_memfs_mount();
    const size_t len = (size_t)(test_phrase_mp3_end - test_phrase_mp3_start);
    test_memfs_write("/memfs/phrase.mp3", test_phrase_mp3_start, len);

    /* the same phrase from memory, for reference */
    const audio_clip_t mem = {.name = "mem", .format = AUDIO_FORMAT_MP3, .data = test_phrase_mp3_start, .len = len};
    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&mem));
    events_wait(1);
    const size_t mem_total = s_sink.total;
    const uint32_t mem_hash = capture_hash();
    test_sink_reset(&s_sink, false);

    /* path and name are copied; format, data and len are ignored */
    char path[AUDIO_CLIP_PATH_MAX + 1];
    strlcpy(path, "/memfs/phrase.mp3", sizeof(path));
    const audio_clip_t file = {.name = "file", .format = AUDIO_FORMAT_WAV, .path = path};
    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&file));
    strlcpy(path, "/memfs/elsewhere.mp3", sizeof(path));
    events_wait(2);
    assert_event(1, "file", AUDIO_ENGINE_COMPLETED);
    TEST_ASSERT_EQUAL(mem_total, s_sink.total);
    TEST_ASSERT_EQUAL_HEX32(mem_hash, capture_hash());

    /* repeated file plays leak nothing */
    strlcpy(path, "/memfs/phrase.mp3", sizeof(path));
    const size_t heap_before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    for (int i = 0; i < 10; i++) {
        TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&file));
        events_wait(3 + i);
    }
    const size_t heap_after = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    printf("streamed clip: %u frames, same as from memory; heap %u -> %u B after 10 file plays\n",
           (unsigned)mem_total, (unsigned)heap_before, (unsigned)heap_after);
    TEST_ASSERT_TRUE(heap_after >= heap_before);
    events_reset();

    /* a missing file fails without a sound */
    test_sink_reset(&s_sink, false);
    const audio_clip_t missing = {.name = "missing", .path = "/memfs/missing.mp3"};
    TEST_ASSERT_EQUAL(ESP_OK, audio_engine_play(&missing));
    events_wait(1);
    assert_event(0, "missing", AUDIO_ENGINE_FAILED);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, s_events[0].err);
    TEST_ASSERT_EQUAL(0, s_sink.total);
    TEST_ASSERT_TRUE(audio_engine_wait_idle(1000));
    test_memfs_unmount();
}

TEST_CASE("engine: rejects bad clip arguments", "[engine]")
{
    engine_setup(false);
    char long_path[AUDIO_CLIP_PATH_MAX + 2];
    memset(long_path, 'a', sizeof(long_path) - 1);
    long_path[0] = '/';
    long_path[sizeof(long_path) - 1] = '\0';
    const audio_clip_t too_long = {.name = "x", .path = long_path};
    const audio_clip_t empty_path = {.name = "x", .path = ""};
    const audio_clip_t no_data = {.name = "x", .format = AUDIO_FORMAT_MP3};
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, audio_engine_play(NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, audio_engine_play(&too_long));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, audio_engine_play(&empty_path));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, audio_engine_play(&no_data));
    TEST_ASSERT_TRUE(audio_engine_wait_idle(100));
}
