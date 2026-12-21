#pragma once

/*
 * Byte sources for streamed decoding: the MP3 reader and the upload check pull data through a
 * read callback, so a sound file is never held in RAM (plan §5).
 */

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Reads up to len bytes into buf. Returns the count (1..len), 0 at the end of the stream, or a
 * negative value after a read error. May return fewer bytes than asked at any time.
 */
typedef int (*audio_stream_read_fn)(void *ctx, uint8_t *buf, size_t len);

/** A file opened for streaming (POSIX file descriptor, any VFS path such as LittleFS). */
typedef struct {
    int fd;
} audio_file_stream_t;

/** Opens path for reading. ESP_ERR_NOT_FOUND if it does not exist, ESP_FAIL for other errors. */
esp_err_t audio_file_stream_open(audio_file_stream_t *stream, const char *path);

/** audio_stream_read_fn for an audio_file_stream_t (pass the stream as ctx). */
int audio_file_stream_read(void *ctx, uint8_t *buf, size_t len);

/** Closes the file. Safe to call twice. */
void audio_file_stream_close(audio_file_stream_t *stream);

#ifdef __cplusplus
}
#endif
