#include <stdlib.h>
#include <string.h>
#include "audio_wav.h"
#include "test_support.h"
#include "unity.h"

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

TEST_CASE("wav: parses test phrase", "[wav]")
{
    const size_t len = (size_t)(test_phrase_wav_end - test_phrase_wav_start);
    audio_wav_info_t info;
    TEST_ASSERT_EQUAL(ESP_OK, audio_wav_parse(test_phrase_wav_start, len, &info));
    TEST_ASSERT_EQUAL_UINT32(16000, info.sample_rate);
    TEST_ASSERT_EQUAL_UINT16(1, info.channels);
    TEST_ASSERT_EQUAL_UINT16(16, info.bits_per_sample);
    TEST_ASSERT_EQUAL(len - 44, info.data_bytes);

    audio_wav_reader_t reader;
    TEST_ASSERT_EQUAL(ESP_OK, audio_wav_open(&reader, test_phrase_wav_start, len));
    int16_t buf[300];
    size_t total = 0;
    int n;
    while ((n = audio_wav_read(&reader, buf, 300)) > 0) {
        total += (size_t)n;
    }
    TEST_ASSERT_EQUAL(0, n);
    TEST_ASSERT_EQUAL(info.data_bytes / 2, total);
}

TEST_CASE("wav: skips odd sized chunk before data", "[wav]")
{
    size_t base_len;
    uint8_t *base = test_build_wav(1, 1, 16000, 16, 7, 10, &base_len);
    /* insert "LIST", size 3, 3 bytes, 1 pad byte between fmt and data */
    const size_t extra = 8 + 3 + 1;
    uint8_t *buf = malloc(base_len + extra);
    memcpy(buf, base, 36);
    memcpy(buf + 36, "LIST", 4);
    put32(buf + 40, 3);
    memcpy(buf + 44, "abc\0", 4);
    memcpy(buf + 48, base + 36, base_len - 36);

    audio_wav_info_t info;
    TEST_ASSERT_EQUAL(ESP_OK, audio_wav_parse(buf, base_len + extra, &info));
    TEST_ASSERT_EQUAL(20, info.data_bytes);
    TEST_ASSERT_EQUAL_PTR(buf + 56, info.data);
    free(buf);
    free(base);
}

TEST_CASE("wav: rejects bad headers", "[wav]")
{
    size_t len;
    uint8_t *buf = test_build_wav(1, 1, 16000, 16, 0, 10, &len);
    audio_wav_info_t info;

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, audio_wav_parse(buf, 8, &info));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, audio_wav_parse(buf, 20, &info));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, audio_wav_parse(buf, 36, &info)); /* no data chunk */

    memcpy(buf, "RIFX", 4);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, audio_wav_parse(buf, len, &info));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, audio_wav_parse(NULL, len, &info));
    free(buf);

    buf = test_build_wav(3, 1, 16000, 32, 0, 10, &len); /* IEEE float */
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, audio_wav_parse(buf, len, &info));
    free(buf);

    buf = test_build_wav(1, 1, 16000, 8, 0, 10, &len);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, audio_wav_parse(buf, len, &info));
    free(buf);
}

TEST_CASE("wav: huge chunk sizes stay inside buffer", "[wav]")
{
    size_t len;
    uint8_t *buf = test_build_wav(1, 1, 16000, 16, 0, 10, &len);
    audio_wav_info_t info;

    put32(buf + 40, 0x7FFFFFFF); /* data longer than the file: clamped */
    TEST_ASSERT_EQUAL(ESP_OK, audio_wav_parse(buf, len, &info));
    TEST_ASSERT_EQUAL(20, info.data_bytes);

    memcpy(buf + 36, "junk", 4); /* unknown chunk claiming 4 GiB */
    put32(buf + 40, 0xFFFFFFF0);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, audio_wav_parse(buf, len, &info));
    free(buf);
}

TEST_CASE("wav: open requires mono 16k", "[wav]")
{
    size_t len;
    audio_wav_reader_t reader;
    uint8_t *buf = test_build_wav(1, 2, 16000, 16, 0, 10, &len);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, audio_wav_open(&reader, buf, len));
    free(buf);

    buf = test_build_wav(1, 1, 44100, 16, 0, 10, &len);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, audio_wav_open(&reader, buf, len));
    free(buf);
}
