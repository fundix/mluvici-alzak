#pragma once

#include <stddef.h>
#include <stdint.h>
#include "audio_stream.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * MP3 decoder state with a 4 KiB input window, about 15 KiB. Decoding a frame also needs about
 * 16 KiB of stack.
 */
typedef struct audio_mp3_reader audio_mp3_reader_t;

audio_mp3_reader_t *audio_mp3_reader_create(void);
void audio_mp3_reader_destroy(audio_mp3_reader_t *reader);

/**
 * Prepares reader to decode an MP3 held in memory (buf must outlive the decoding).
 * Skips ID3v2 tags and decodes the first frame. Returns ESP_ERR_NOT_SUPPORTED unless the
 * stream is MPEG audio layer III, mono, 16 kHz, and ESP_ERR_INVALID_RESPONSE when no frame decodes.
 */
esp_err_t audio_mp3_open(audio_mp3_reader_t *reader, const uint8_t *buf, size_t len);

/**
 * Like audio_mp3_open(), but pulls the MP3 through read(ctx, ...) into the reader's 4 KiB
 * window, refilled as frames are consumed; the whole file is never held in RAM. read and ctx
 * must stay valid until the decoding ends. A failed read ends the stream with ESP_FAIL.
 * The decoded samples are the same as with audio_mp3_open() on the same bytes.
 */
esp_err_t audio_mp3_open_stream(audio_mp3_reader_t *reader, audio_stream_read_fn read, void *ctx);

/**
 * Reads up to max_samples mono samples. Returns the number read, 0 at the end, or -1 after a
 * decode or read error (see audio_mp3_last_error). Always makes progress: corrupt data ends the stream.
 */
int audio_mp3_read(void *reader, int16_t *out, size_t max_samples);

/** ESP_OK, or why the last open or read failed. */
esp_err_t audio_mp3_last_error(const audio_mp3_reader_t *reader);

/**
 * Upload check: walks the MPEG frame headers of a complete file without decoding it, so it needs
 * well under 2 KiB of stack and no decoder state. Tolerates ID3v2 tags in front, some junk
 * before the first frame, a trailing ID3v1 tag and a cut-off last frame.
 *  - ESP_OK: at least one frame, all frames MPEG-1/2 layer III, mono, 16 kHz.
 *  - ESP_ERR_NOT_SUPPORTED: another audio format (other MPEG layer, rate or channels; WAV, Ogg,
 *    FLAC or MP4 container).
 *  - ESP_ERR_INVALID_RESPONSE: no frame found, or garbage between frames.
 *  - ESP_FAIL: read error.
 */
esp_err_t audio_mp3_validate_stream(audio_stream_read_fn read, void *ctx);

/** audio_mp3_validate_stream() on a file. ESP_ERR_NOT_FOUND if path does not exist. */
esp_err_t audio_mp3_validate_file(const char *path);

#ifdef __cplusplus
}
#endif
