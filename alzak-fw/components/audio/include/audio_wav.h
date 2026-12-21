#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const uint8_t *data;      /* first PCM byte, inside the parsed buffer */
    size_t data_bytes;        /* PCM bytes, a multiple of 2 */
    uint32_t sample_rate;
    uint16_t channels;
    uint16_t bits_per_sample;
} audio_wav_info_t;

/**
 * Parses a RIFF/WAVE buffer without reading outside it.
 * Returns ESP_ERR_INVALID_ARG if it is not WAVE, ESP_ERR_INVALID_SIZE if it is truncated or has
 * no data chunk, and ESP_ERR_NOT_SUPPORTED for anything but 16-bit integer PCM.
 * A data chunk longer than the buffer is clamped to the bytes present.
 */
esp_err_t audio_wav_parse(const uint8_t *buf, size_t len, audio_wav_info_t *out);

typedef struct {
    const uint8_t *pos;
    size_t remaining_samples;
} audio_wav_reader_t;

/** Opens a WAV buffer for playback. Returns ESP_ERR_NOT_SUPPORTED unless it is mono 16 kHz 16-bit PCM. */
esp_err_t audio_wav_open(audio_wav_reader_t *reader, const uint8_t *buf, size_t len);

/** Reads up to max_samples mono samples. Returns the number read, 0 at the end. */
int audio_wav_read(void *reader, int16_t *out, size_t max_samples);

#ifdef __cplusplus
}
#endif
