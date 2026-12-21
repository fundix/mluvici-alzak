#include "audio_stream.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <unistd.h>

esp_err_t audio_file_stream_open(audio_file_stream_t *stream, const char *path)
{
    if (stream == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    stream->fd = -1;
    if (path == NULL || path[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return errno == ENOENT ? ESP_ERR_NOT_FOUND : ESP_FAIL;
    }
    stream->fd = fd;
    return ESP_OK;
}

int audio_file_stream_read(void *ctx, uint8_t *buf, size_t len)
{
    audio_file_stream_t *stream = ctx;
    if (stream == NULL || stream->fd < 0 || buf == NULL) {
        return -1;
    }
    if (len > INT_MAX) {
        len = INT_MAX;
    }
    for (;;) {
        ssize_t n = read(stream->fd, buf, len);
        if (n >= 0) {
            return (int)n;
        }
        if (errno != EINTR) {
            return -1;
        }
    }
}

void audio_file_stream_close(audio_file_stream_t *stream)
{
    if (stream != NULL && stream->fd >= 0) {
        close(stream->fd);
        stream->fd = -1;
    }
}
