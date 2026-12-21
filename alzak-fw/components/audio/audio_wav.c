#include "audio_wav.h"

#include <stdbool.h>
#include <string.h>
#include "audio_sink.h"

_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "WAV samples are copied as little-endian");

#define WAV_FORMAT_PCM 1

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

esp_err_t audio_wav_parse(const uint8_t *buf, size_t len, audio_wav_info_t *out)
{
    if (buf == NULL || out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (len < 12) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WAVE", 4) != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    bool have_fmt = false;
    audio_wav_info_t info = {0};
    size_t pos = 12;

    while (len - pos >= 8) {
        const uint8_t *chunk = buf + pos;
        const uint32_t size = rd32(chunk + 4);
        const size_t body = pos + 8;
        const size_t avail = len - body;

        if (memcmp(chunk, "fmt ", 4) == 0) {
            if (size < 16 || avail < 16) {
                return ESP_ERR_INVALID_SIZE;
            }
            uint16_t format = rd16(chunk + 8);
            info.channels = rd16(chunk + 10);
            info.sample_rate = rd32(chunk + 12);
            info.bits_per_sample = rd16(chunk + 22);
            if (info.channels == 0 || info.sample_rate == 0) {
                return ESP_ERR_INVALID_ARG;
            }
            if (format != WAV_FORMAT_PCM || info.bits_per_sample != 16) {
                return ESP_ERR_NOT_SUPPORTED;
            }
            have_fmt = true;
        } else if (memcmp(chunk, "data", 4) == 0) {
            if (!have_fmt) {
                return ESP_ERR_INVALID_ARG;
            }
            size_t bytes = size <= avail ? (size_t)size : avail; /* clamp truncated files */
            info.data = buf + body;
            info.data_bytes = bytes & ~(size_t)1;
            *out = info;
            return ESP_OK;
        }

        /* Skip the chunk; RIFF pads odd-sized chunks with one byte. */
        if (size > avail) {
            return ESP_ERR_INVALID_SIZE;
        }
        size_t step = (size_t)size + (size & 1u);
        if (step > avail) {
            break;
        }
        pos = body + step;
    }
    return have_fmt ? ESP_ERR_INVALID_SIZE : ESP_ERR_INVALID_ARG;
}

esp_err_t audio_wav_open(audio_wav_reader_t *reader, const uint8_t *buf, size_t len)
{
    if (reader == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    audio_wav_info_t info;
    esp_err_t err = audio_wav_parse(buf, len, &info);
    if (err != ESP_OK) {
        return err;
    }
    if (info.channels != 1 || info.sample_rate != AUDIO_SAMPLE_RATE_HZ) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    reader->pos = info.data;
    reader->remaining_samples = info.data_bytes / 2;
    return ESP_OK;
}

int audio_wav_read(void *ctx, int16_t *out, size_t max_samples)
{
    audio_wav_reader_t *reader = ctx;
    size_t n = max_samples < reader->remaining_samples ? max_samples : reader->remaining_samples;
    memcpy(out, reader->pos, n * sizeof(int16_t)); /* source may be unaligned */
    reader->pos += n * sizeof(int16_t);
    reader->remaining_samples -= n;
    return (int)n;
}
