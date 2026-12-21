#include "test_support.h"

#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define TEST_SINK_FLUSH_FRAMES 1440 /* same as the default I2S DMA: 6 x 240 frames */

static esp_err_t sink_write(audio_sink_t *base, const int16_t *frames, size_t frame_count, uint32_t timeout_ms)
{
    (void)timeout_ms;
    test_sink_t *sink = (test_sink_t *)base;
    if (sink->total < sink->capacity) {
        size_t room = sink->capacity - sink->total;
        size_t n = frame_count < room ? frame_count : room;
        memcpy(sink->frames + 2 * sink->total, frames, n * 2 * sizeof(int16_t));
    }
    sink->total += frame_count;
    sink->writes++;
    if (sink->realtime) {
        vTaskDelay(pdMS_TO_TICKS(frame_count * 1000 / AUDIO_SAMPLE_RATE_HZ));
    } else if (sink->writes % 8 == 0) {
        vTaskDelay(1); /* let the idle task run */
    }
    return ESP_OK;
}

void test_sink_init(test_sink_t *sink, size_t capture_frames)
{
    memset(sink, 0, sizeof(*sink));
    sink->frames = calloc(capture_frames, 2 * sizeof(int16_t));
    sink->capacity = sink->frames ? capture_frames : 0;
    sink->base.write = sink_write;
    sink->base.flush_frames = TEST_SINK_FLUSH_FRAMES;
}

void test_sink_reset(test_sink_t *sink, bool realtime)
{
    if (sink->frames) {
        memset(sink->frames, 0, sink->capacity * 2 * sizeof(int16_t));
    }
    sink->total = 0;
    sink->writes = 0;
    sink->realtime = realtime;
}

long test_sink_last_nonzero(const test_sink_t *sink)
{
    size_t n = sink->total < sink->capacity ? sink->total : sink->capacity;
    for (size_t i = n; i > 0; i--) {
        if (sink->frames[2 * (i - 1)] != 0 || sink->frames[2 * (i - 1) + 1] != 0) {
            return (long)(i - 1);
        }
    }
    return -1;
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    put16(p, (uint16_t)v);
    put16(p + 2, (uint16_t)(v >> 16));
}

uint8_t *test_build_wav(uint16_t format, uint16_t channels, uint32_t rate, uint16_t bits,
                        int16_t value, size_t frames, size_t *out_len)
{
    const size_t data_bytes = frames * channels * sizeof(int16_t);
    const size_t len = 44 + data_bytes;
    uint8_t *buf = malloc(len);
    if (buf == NULL) {
        return NULL;
    }
    memcpy(buf, "RIFF", 4);
    put32(buf + 4, (uint32_t)(len - 8));
    memcpy(buf + 8, "WAVEfmt ", 8);
    put32(buf + 16, 16);
    put16(buf + 20, format);
    put16(buf + 22, channels);
    put32(buf + 24, rate);
    put32(buf + 28, rate * channels * (bits / 8u));
    put16(buf + 32, (uint16_t)(channels * (bits / 8u)));
    put16(buf + 34, bits);
    memcpy(buf + 36, "data", 4);
    put32(buf + 40, (uint32_t)data_bytes);
    for (size_t i = 0; i < data_bytes / 2; i++) {
        put16(buf + 44 + 2 * i, (uint16_t)value);
    }
    *out_len = len;
    return buf;
}

void test_fill_noise(uint8_t *buf, size_t len, uint32_t seed)
{
    uint32_t x = seed ? seed : 1;
    for (size_t i = 0; i < len; i++) {
        x = x * 1664525u + 1013904223u;
        buf[i] = (uint8_t)(x >> 24);
    }
}
