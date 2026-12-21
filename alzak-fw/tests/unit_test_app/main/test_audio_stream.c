#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio_mp3.h"
#include "audio_stream.h"
#include "esp_blockdev.h"
#include "esp_heap_caps.h"
#include "esp_littlefs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "test_support.h"
#include "unity.h"

/* ---- A LittleFS on a RAM block device at /memfs, so file tests never touch the flash partition.
 *      test_engine.c uses it too. ---- */

#define MEMFS_SIZE  (32 * 1024)
#define MEMFS_ERASE 1024

static struct {
    esp_blockdev_t dev;
    uint8_t *mem;
} s_disk;

static esp_err_t ram_read(esp_blockdev_handle_t h, uint8_t *dst, size_t dst_size, uint64_t addr, size_t len)
{
    if (addr + len > MEMFS_SIZE || len > dst_size) {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(dst, s_disk.mem + addr, len);
    return ESP_OK;
}

static esp_err_t ram_write(esp_blockdev_handle_t h, const uint8_t *src, uint64_t addr, size_t len)
{
    if (addr + len > MEMFS_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }
    memcpy(s_disk.mem + addr, src, len);
    return ESP_OK;
}

static esp_err_t ram_erase(esp_blockdev_handle_t h, uint64_t addr, size_t len)
{
    if (addr + len > MEMFS_SIZE) {
        return ESP_ERR_INVALID_SIZE;
    }
    memset(s_disk.mem + addr, 0xFF, len);
    return ESP_OK;
}

static esp_err_t ram_sync(esp_blockdev_handle_t h) { return ESP_OK; }

static const esp_blockdev_ops_t RAM_OPS = {.read = ram_read, .write = ram_write, .erase = ram_erase, .sync = ram_sync};

void test_memfs_unmount(void)
{
    if (s_disk.mem != NULL) {
        esp_vfs_littlefs_unregister_blockdev(&s_disk.dev);
        free(s_disk.mem);
        s_disk.mem = NULL;
    }
}

/* Mounts an empty file system; one left over by a failed test is dropped first. */
void test_memfs_mount(void)
{
    test_memfs_unmount();
    s_disk.mem = malloc(MEMFS_SIZE);
    TEST_ASSERT_NOT_NULL(s_disk.mem);
    memset(s_disk.mem, 0xFF, MEMFS_SIZE);
    s_disk.dev = (esp_blockdev_t){
        .ctx = &s_disk,
        .device_flags = ESP_BLOCKDEV_FLAGS_CONFIG_DEFAULT(),
        .geometry = {.disk_size = MEMFS_SIZE, .read_size = 128, .write_size = 128, .erase_size = MEMFS_ERASE},
        .ops = &RAM_OPS,
    };
    const esp_vfs_littlefs_conf_t conf = {.base_path = "/memfs", .blockdev = &s_disk.dev, .format_if_mount_failed = 1};
    TEST_ASSERT_EQUAL(ESP_OK, esp_vfs_littlefs_register(&conf));
}

void test_memfs_write(const char *path, const uint8_t *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL(len, fwrite(data, 1, len, f));
    TEST_ASSERT_EQUAL(0, fclose(f));
}

/* ---- A memory source that hands out bytes in awkward chunks ---- */

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
    const size_t *chunks;  /* chunk sizes, used in turn; NULL: as much as asked */
    size_t n_chunks;
    size_t next_chunk;
    size_t fail_at;        /* a read that would pass this offset fails; SIZE_MAX: never */
    bool endless_noise;    /* ignore data, never end */
    uint32_t noise;
    size_t delivered;
} mem_src_t;

static int mem_read(void *ctx, uint8_t *buf, size_t len)
{
    mem_src_t *s = ctx;
    size_t n = len;
    if (s->chunks != NULL) {
        size_t c = s->chunks[s->next_chunk++ % s->n_chunks];
        n = c < n ? c : n;
    }
    if (s->endless_noise) {
        for (size_t i = 0; i < n; i++) {
            s->noise = s->noise * 1664525u + 1013904223u;
            buf[i] = (uint8_t)(s->noise >> 24);
        }
        s->delivered += n;
        return (int)n;
    }
    if (s->pos + n > s->fail_at) {
        return -1;
    }
    if (n > s->len - s->pos) {
        n = s->len - s->pos;
    }
    memcpy(buf, s->data + s->pos, n);
    s->pos += n;
    s->delivered += n;
    return (int)n;
}

static mem_src_t mem_src(const uint8_t *data, size_t len)
{
    return (mem_src_t){.data = data, .len = len, .fail_at = SIZE_MAX};
}

static size_t phrase_len(void)
{
    return (size_t)(test_phrase_mp3_end - test_phrase_mp3_start);
}

/* ---- Streamed decoding ---- */

#define READ_SAMPLES 512
static int16_t s_mem_pcm[READ_SAMPLES];
static int16_t s_stream_pcm[READ_SAMPLES];

/* Decodes data from memory and through src side by side; the samples must be identical. */
static size_t decode_both_equal(const uint8_t *data, size_t len, mem_src_t *src)
{
    audio_mp3_reader_t *mem = audio_mp3_reader_create();
    audio_mp3_reader_t *stream = audio_mp3_reader_create();
    TEST_ASSERT_NOT_NULL(mem);
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_open(mem, data, len));
    TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_open_stream(stream, mem_read, src));
    size_t total = 0;
    for (int calls = 0; calls < 1000; calls++) {
        int a = audio_mp3_read(mem, s_mem_pcm, READ_SAMPLES);
        int b = audio_mp3_read(stream, s_stream_pcm, READ_SAMPLES);
        TEST_ASSERT_EQUAL(a, b);
        if (a <= 0) {
            TEST_ASSERT_EQUAL(0, a);
            break;
        }
        TEST_ASSERT_EQUAL_INT16_ARRAY(s_mem_pcm, s_stream_pcm, a);
        total += (size_t)a;
    }
    TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_last_error(stream));
    audio_mp3_reader_destroy(mem);
    audio_mp3_reader_destroy(stream);
    return total;
}

TEST_CASE("audio stream: streamed mp3 equals memory mp3", "[audio_stream]")
{
    mem_src_t src = mem_src(test_phrase_mp3_start, phrase_len());
    size_t total = decode_both_equal(test_phrase_mp3_start, phrase_len(), &src);
    TEST_ASSERT_TRUE(total > 28000 && total < 33000);
    TEST_ASSERT_EQUAL(phrase_len(), src.delivered);
}

TEST_CASE("audio stream: awkward chunk sizes decode the same", "[audio_stream]")
{
    static const size_t one[] = {1};
    static const size_t seven[] = {7};
    static const size_t three_hundred[] = {300};
    static const size_t mixed[] = {1, 7, 300, 4096, 13, 2, 1500};
    const struct {
        const size_t *chunks;
        size_t n;
    } patterns[] = {{one, 1}, {seven, 1}, {three_hundred, 1}, {mixed, 7}};

    for (size_t i = 0; i < sizeof(patterns) / sizeof(patterns[0]); i++) {
        mem_src_t src = mem_src(test_phrase_mp3_start, phrase_len());
        src.chunks = patterns[i].chunks;
        src.n_chunks = patterns[i].n;
        size_t total = decode_both_equal(test_phrase_mp3_start, phrase_len(), &src);
        TEST_ASSERT_TRUE(total > 28000 && total < 33000);
    }
}

/* Reads a stream to its end; fails the test if it never ends. Returns the final return value. */
static int drain(audio_mp3_reader_t *r, size_t *total)
{
    *total = 0;
    for (int calls = 0; calls < 1000; calls++) {
        int n = audio_mp3_read(r, s_stream_pcm, READ_SAMPLES);
        if (n <= 0) {
            return n;
        }
        *total += (size_t)n;
    }
    TEST_FAIL_MESSAGE("stream did not end");
    return 0;
}

TEST_CASE("audio stream: truncated and corrupt streams terminate", "[audio_stream]")
{
    static const size_t seven[] = {7};
    audio_mp3_reader_t *r = audio_mp3_reader_create();
    size_t total;

    /* cut off after 3000 bytes */
    mem_src_t src = mem_src(test_phrase_mp3_start, 3000);
    src.chunks = seven;
    src.n_chunks = 1;
    TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_open_stream(r, mem_read, &src));
    TEST_ASSERT_EQUAL(0, drain(r, &total));
    TEST_ASSERT_TRUE(total > 5000 && total < 16000);

    /* noise in the middle */
    const size_t len = phrase_len();
    uint8_t *copy = malloc(len);
    TEST_ASSERT_NOT_NULL(copy);
    memcpy(copy, test_phrase_mp3_start, len);
    test_fill_noise(copy + 3000, 700, 7);
    src = mem_src(copy, len);
    TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_open_stream(r, mem_read, &src));
    int last = drain(r, &total);
    TEST_ASSERT_TRUE(last == 0 || last == -1);
    TEST_ASSERT_TRUE(total > 5000);

    /* nothing, noise, a tag only, a tag longer than the stream */
    src = mem_src(copy, 0);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE, audio_mp3_open_stream(r, mem_read, &src));
    test_fill_noise(copy, 4096, 42);
    src = mem_src(copy, 4096);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, audio_mp3_open_stream(r, mem_read, &src));
    TEST_ASSERT_EQUAL(-1, audio_mp3_read(r, s_stream_pcm, READ_SAMPLES));
    memset(copy, 0, 64);
    memcpy(copy, "ID3\x04\x00\x00\x00\x00\x00\x36", 10);
    src = mem_src(copy, 64);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE, audio_mp3_open_stream(r, mem_read, &src));
    memcpy(copy, "ID3\x04\x00\x00\x00\x7f\x7f\x7f", 10);
    src = mem_src(copy, 64);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE, audio_mp3_open_stream(r, mem_read, &src));

    free(copy);
    audio_mp3_reader_destroy(r);
}

TEST_CASE("audio stream: other rates and endless garbage end with an error", "[audio_stream]")
{
    audio_mp3_reader_t *r = audio_mp3_reader_create();
    mem_src_t src = mem_src(rate_44k_mp3_start, (size_t)(rate_44k_mp3_end - rate_44k_mp3_start));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, audio_mp3_open_stream(r, mem_read, &src));
    src = (mem_src_t){.endless_noise = true, .noise = 1234, .fail_at = SIZE_MAX};
    TEST_ASSERT_NOT_EQUAL(ESP_OK, audio_mp3_open_stream(r, mem_read, &src));
    TEST_ASSERT_TRUE(src.delivered < 128 * 1024);
    audio_mp3_reader_destroy(r);
}

TEST_CASE("audio stream: read error ends the stream", "[audio_stream]")
{
    audio_mp3_reader_t *r = audio_mp3_reader_create();
    size_t total;

    mem_src_t src = mem_src(test_phrase_mp3_start, phrase_len());
    src.fail_at = 0;
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_mp3_open_stream(r, mem_read, &src));

    src = mem_src(test_phrase_mp3_start, phrase_len());
    src.fail_at = 5000;
    TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_open_stream(r, mem_read, &src));
    TEST_ASSERT_EQUAL(-1, drain(r, &total));
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_mp3_last_error(r));
    TEST_ASSERT_TRUE(total > 0 && total < 28000);

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, audio_mp3_open_stream(r, NULL, &src));
    audio_mp3_reader_destroy(r);
}

/* ---- Upload validation ---- */

static esp_err_t validate(const uint8_t *data, size_t len)
{
    mem_src_t src = mem_src(data, len);
    return audio_mp3_validate_stream(mem_read, &src);
}

/* count frames of 4-byte header h followed by zeros, frame_len bytes each */
static uint8_t *build_frames(const uint8_t h[4], size_t frame_len, size_t count, size_t *out_len)
{
    uint8_t *buf = calloc(count, frame_len);
    TEST_ASSERT_NOT_NULL(buf);
    for (size_t i = 0; i < count; i++) {
        memcpy(buf + i * frame_len, h, 4);
    }
    *out_len = count * frame_len;
    return buf;
}

TEST_CASE("mp3 validate: accepts the test phrase", "[audio_stream]")
{
    static const size_t one[] = {1};
    static const size_t mixed[] = {7, 300, 1, 13};
    TEST_ASSERT_EQUAL(ESP_OK, validate(test_phrase_mp3_start, phrase_len()));

    mem_src_t src = mem_src(test_phrase_mp3_start, phrase_len());
    src.chunks = one;
    src.n_chunks = 1;
    TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_validate_stream(mem_read, &src));
    src = mem_src(test_phrase_mp3_start, phrase_len());
    src.chunks = mixed;
    src.n_chunks = 4;
    TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_validate_stream(mem_read, &src));

    /* mono 16 kHz frames built by hand, no tag */
    static const uint8_t mono16k[4] = {0xFF, 0xF3, 0x58, 0xC4}; /* MPEG-2 layer III 40 kbit/s */
    size_t len;
    uint8_t *frames = build_frames(mono16k, 180, 3, &len);
    TEST_ASSERT_EQUAL(ESP_OK, validate(frames, len));
    TEST_ASSERT_EQUAL(ESP_OK, validate(frames, 180)); /* a single frame */
    free(frames);
}

TEST_CASE("mp3 validate: rejects other formats and garbage", "[audio_stream]")
{
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED,
                      validate(rate_44k_mp3_start, (size_t)(rate_44k_mp3_end - rate_44k_mp3_start)));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED,
                      validate(test_phrase_wav_start, (size_t)(test_phrase_wav_end - test_phrase_wav_start)));

    static const uint8_t stereo16k[4] = {0xFF, 0xF3, 0x58, 0x04};
    static const uint8_t mono22k[4] = {0xFF, 0xF3, 0x50, 0xC4};   /* 130-byte frames */
    static const uint8_t layer2[4] = {0xFF, 0xFD, 0x90, 0xC4};    /* MPEG-1 layer II 160 kbit/s 44.1 kHz */
    size_t len;
    uint8_t *frames = build_frames(stereo16k, 180, 4, &len);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, validate(frames, len));
    free(frames);
    frames = build_frames(mono22k, 130, 4, &len);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, validate(frames, len));
    free(frames);
    frames = build_frames(layer2, 522, 4, &len);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, validate(frames, len));
    free(frames);

    uint8_t *buf = malloc(8192);
    TEST_ASSERT_NOT_NULL(buf);
    test_fill_noise(buf, 8192, 42);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE, validate(buf, 8192));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE, validate(buf, 0));
    memset(buf, 0, 64);
    memcpy(buf, "ID3\x04\x00\x00\x00\x00\x00\x36", 10); /* a tag and nothing else */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE, validate(buf, 64));
    memset(buf, 0, 8192);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE, validate(buf, 8192)); /* silence of zeros */
    free(buf);
}

TEST_CASE("mp3 validate: tags, junk and damage", "[audio_stream]")
{
    const size_t len = phrase_len();
    const size_t tag = 45; /* the phrase's ID3v2 tag */
    uint8_t *buf = malloc(len + 256);
    TEST_ASSERT_NOT_NULL(buf);

    /* trailing ID3v1 tag */
    memcpy(buf, test_phrase_mp3_start, len);
    memset(buf + len, ' ', 128);
    memcpy(buf + len, "TAG", 3);
    TEST_ASSERT_EQUAL(ESP_OK, validate(buf, len + 128));

    /* zero padding between the tag and the first frame */
    memcpy(buf, test_phrase_mp3_start, tag);
    memset(buf + tag, 0, 100);
    memcpy(buf + tag + 100, test_phrase_mp3_start + tag, len - tag);
    TEST_ASSERT_EQUAL(ESP_OK, validate(buf, len + 100));

    /* cut off inside the last frame: still decodable */
    TEST_ASSERT_EQUAL(ESP_OK, validate(test_phrase_mp3_start, len - 50));

    /* garbage after the last frame, and noise inside the stream */
    memcpy(buf, test_phrase_mp3_start, len);
    memset(buf + len, 0x55, 50);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE, validate(buf, len + 50));
    test_fill_noise(buf + 3000, 700, 7);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE, validate(buf, len));
    free(buf);

    /* an ID3v2 tag larger than both windows (6000 bytes, e.g. cover art), read in odd chunks */
    static const size_t odd[] = {7, 300, 1};
    const size_t big = 6000 + len - tag;
    buf = calloc(1, big);
    TEST_ASSERT_NOT_NULL(buf);
    memcpy(buf, "ID3\x04\x00\x00\x00\x00\x2e\x66", 10); /* 5990 + 10 header bytes */
    memcpy(buf + 6000, test_phrase_mp3_start + tag, len - tag);
    mem_src_t src = {.data = buf, .len = big, .fail_at = SIZE_MAX, .chunks = odd, .n_chunks = 3};
    TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_validate_stream(mem_read, &src));
    src = (mem_src_t){.data = buf, .len = big, .fail_at = SIZE_MAX, .chunks = odd, .n_chunks = 3};
    TEST_ASSERT_TRUE(decode_both_equal(buf, big, &src) > 28000);
    free(buf);
}

TEST_CASE("mp3 validate: read errors and files", "[audio_stream]")
{
    mem_src_t src = mem_src(test_phrase_mp3_start, phrase_len());
    src.fail_at = 2000;
    TEST_ASSERT_EQUAL(ESP_FAIL, audio_mp3_validate_stream(mem_read, &src));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, audio_mp3_validate_stream(NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, audio_mp3_validate_file(NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, audio_mp3_validate_file(""));

    test_memfs_mount();
    test_memfs_write("/memfs/phrase.mp3", test_phrase_mp3_start, phrase_len());
    test_memfs_write("/memfs/rate44k.mp3", rate_44k_mp3_start, (size_t)(rate_44k_mp3_end - rate_44k_mp3_start));
    TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_validate_file("/memfs/phrase.mp3"));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, audio_mp3_validate_file("/memfs/rate44k.mp3"));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, audio_mp3_validate_file("/memfs/missing.mp3"));

    /* repeated checks leak nothing */
    const size_t heap_before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    for (int i = 0; i < 20; i++) {
        TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_validate_file("/memfs/phrase.mp3"));
    }
    TEST_ASSERT_EQUAL(heap_before, heap_caps_get_free_size(MALLOC_CAP_8BIT));

    /* the file reader alone */
    audio_file_stream_t file;
    uint8_t head[4];
    TEST_ASSERT_EQUAL(ESP_OK, audio_file_stream_open(&file, "/memfs/phrase.mp3"));
    TEST_ASSERT_EQUAL(4, audio_file_stream_read(&file, head, sizeof(head)));
    TEST_ASSERT_EQUAL_MEMORY("ID3", head, 3);
    audio_file_stream_close(&file);
    audio_file_stream_close(&file);
    TEST_ASSERT_EQUAL(-1, audio_file_stream_read(&file, head, sizeof(head)));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, audio_file_stream_open(&file, "/memfs/missing.mp3"));
    test_memfs_unmount();
}

/* ---- Stack use of the validator, as it runs in an HTTP server task ---- */

#define VALIDATE_TASK_STACK 4096

typedef struct {
    esp_err_t file_result, stream_result;
    uint32_t stack_free;
    TaskHandle_t waiter;
} validate_job_t;

static void validate_task(void *arg)
{
    validate_job_t *job = arg;
    job->file_result = audio_mp3_validate_file("/memfs/phrase.mp3");
    mem_src_t src = mem_src(test_phrase_mp3_start, phrase_len());
    job->stream_result = audio_mp3_validate_stream(mem_read, &src);
    job->stack_free = (uint32_t)uxTaskGetStackHighWaterMark(NULL);
    xTaskNotifyGive(job->waiter);
    vTaskDelete(NULL);
}

TEST_CASE("mp3 validate: stack use stays small", "[audio_stream]")
{
    test_memfs_mount();
    test_memfs_write("/memfs/phrase.mp3", test_phrase_mp3_start, phrase_len());
    validate_job_t job = {.waiter = xTaskGetCurrentTaskHandle()};
    TEST_ASSERT_EQUAL(pdPASS, xTaskCreate(validate_task, "validate", VALIDATE_TASK_STACK, &job, 5, NULL));
    TEST_ASSERT_EQUAL(1, ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5000)));
    test_memfs_unmount();

    const uint32_t used = VALIDATE_TASK_STACK - job.stack_free;
    printf("validate: stack used %u of %u B (file on LittleFS and memory stream)\n",
           (unsigned)used, (unsigned)VALIDATE_TASK_STACK);
    TEST_ASSERT_EQUAL(ESP_OK, job.file_result);
    TEST_ASSERT_EQUAL(ESP_OK, job.stream_result);
    TEST_ASSERT_TRUE(used < 2560);
}
