#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "audio_mp3.h"
#include "esp_timer.h"
#include "test_support.h"
#include "unity.h"

#define MAX_READ_CALLS 10000

static int16_t s_buf[512];

typedef struct {
    size_t total;
    int last;        /* return value of the final read: 0 at the end, -1 after an error */
    int calls;
    int32_t peak;
} decode_result_t;

/* Reads until the stream ends; fails the test if it never ends. */
static decode_result_t decode_all(audio_mp3_reader_t *reader)
{
    decode_result_t r = {0};
    for (r.calls = 0; r.calls < MAX_READ_CALLS; r.calls++) {
        int n = audio_mp3_read(reader, s_buf, 512);
        if (n <= 0) {
            r.last = n;
            return r;
        }
        for (int i = 0; i < n; i++) {
            int32_t a = abs(s_buf[i]);
            if (a > r.peak) {
                r.peak = a;
            }
        }
        r.total += (size_t)n;
    }
    TEST_FAIL_MESSAGE("decoder did not finish");
    return r;
}

static size_t phrase_len(void)
{
    return (size_t)(test_phrase_mp3_end - test_phrase_mp3_start);
}

TEST_CASE("mp3: decodes test phrase", "[mp3]")
{
    audio_mp3_reader_t *reader = audio_mp3_reader_create();
    TEST_ASSERT_NOT_NULL(reader);
    int64_t t0 = esp_timer_get_time();
    TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_open(reader, test_phrase_mp3_start, phrase_len())); /* has an ID3v2 tag */
    decode_result_t r = decode_all(reader);
    int64_t us = esp_timer_get_time() - t0;

    TEST_ASSERT_EQUAL(0, r.last);
    TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_last_error(reader));
    TEST_ASSERT_TRUE(r.total > 28000 && r.total < 33000); /* 1.84 s at 16 kHz plus encoder padding */
    TEST_ASSERT_TRUE(r.peak > 3000);
    printf("decoded %u samples (%.2f s of audio) in %" PRId64 " ms\n",
           (unsigned)r.total, r.total / 16000.0, us / 1000);
    audio_mp3_reader_destroy(reader);
}

TEST_CASE("mp3: rejects other sample rates", "[mp3]")
{
    audio_mp3_reader_t *reader = audio_mp3_reader_create();
    size_t len = (size_t)(rate_44k_mp3_end - rate_44k_mp3_start);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, audio_mp3_open(reader, rate_44k_mp3_start, len));
    TEST_ASSERT_EQUAL(-1, audio_mp3_read(reader, s_buf, 512));
    audio_mp3_reader_destroy(reader);
}

TEST_CASE("mp3: rejects garbage and empty input", "[mp3]")
{
    audio_mp3_reader_t *reader = audio_mp3_reader_create();
    uint8_t *noise = malloc(4096);
    test_fill_noise(noise, 4096, 42);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, audio_mp3_open(reader, noise, 4096));

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE, audio_mp3_open(reader, noise, 0));

    /* an ID3v2 tag that covers the whole buffer */
    memset(noise, 0, 64);
    memcpy(noise, "ID3\x04\x00\x00\x00\x00\x00\x36", 10);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_RESPONSE, audio_mp3_open(reader, noise, 64));
    free(noise);
    audio_mp3_reader_destroy(reader);
}

TEST_CASE("mp3: truncated file ends cleanly", "[mp3]")
{
    audio_mp3_reader_t *reader = audio_mp3_reader_create();
    TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_open(reader, test_phrase_mp3_start, 3000));
    decode_result_t r = decode_all(reader);
    TEST_ASSERT_EQUAL(0, r.last);
    TEST_ASSERT_TRUE(r.total > 5000 && r.total < 16000);
    audio_mp3_reader_destroy(reader);
}

TEST_CASE("mp3: corrupt middle still terminates", "[mp3]")
{
    const size_t len = phrase_len();
    uint8_t *copy = malloc(len);
    memcpy(copy, test_phrase_mp3_start, len);
    test_fill_noise(copy + 3000, 700, 7);

    audio_mp3_reader_t *reader = audio_mp3_reader_create();
    TEST_ASSERT_EQUAL(ESP_OK, audio_mp3_open(reader, copy, len));
    decode_result_t r = decode_all(reader);
    TEST_ASSERT_TRUE(r.last == 0 || r.last == -1);
    TEST_ASSERT_TRUE(r.total > 5000);
    audio_mp3_reader_destroy(reader);
    free(copy);
}
