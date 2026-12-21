#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "audio_sink.h"

extern const uint8_t test_phrase_mp3_start[] asm("_binary_test_phrase_mp3_start");
extern const uint8_t test_phrase_mp3_end[] asm("_binary_test_phrase_mp3_end");
extern const uint8_t test_phrase_wav_start[] asm("_binary_test_phrase_wav_start");
extern const uint8_t test_phrase_wav_end[] asm("_binary_test_phrase_wav_end");
extern const uint8_t rate_44k_mp3_start[] asm("_binary_rate_44k_mp3_start");
extern const uint8_t rate_44k_mp3_end[] asm("_binary_rate_44k_mp3_end");

/** Output that records what the engine writes instead of driving I2S. */
typedef struct {
    audio_sink_t base;
    int16_t *frames;   /* captured stereo frames */
    size_t capacity;   /* frames the capture buffer holds */
    size_t total;      /* frames written since the last reset, captured or not */
    bool realtime;     /* pace writes like the I2S DMA (16 kHz) */
    unsigned writes;
} test_sink_t;

void test_sink_init(test_sink_t *sink, size_t capture_frames);
void test_sink_reset(test_sink_t *sink, bool realtime);

/** Index of the last captured frame with a non-zero sample, or -1. */
long test_sink_last_nonzero(const test_sink_t *sink);

/**
 * Builds a canonical 44-byte-header WAV in a new heap buffer (free with free()).
 * Every 16-bit sample of every channel holds value.
 */
uint8_t *test_build_wav(uint16_t format, uint16_t channels, uint32_t rate, uint16_t bits,
                        int16_t value, size_t frames, size_t *out_len);

/** Deterministic pseudo-random bytes. */
void test_fill_noise(uint8_t *buf, size_t len, uint32_t seed);
