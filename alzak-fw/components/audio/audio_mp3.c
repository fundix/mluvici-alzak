#include "audio_mp3.h"

#include <limits.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "audio_sink.h"

#define MINIMP3_ONLY_MP3
#define MINIMP3_NO_SIMD
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

/* Frames in a row that yield no audio before the stream counts as corrupt. */
#define MP3_MAX_EMPTY_FRAMES 32

/*
 * Stream mode: the input window, and the bytes kept ahead of the decode position. minimp3 accepts
 * a frame only when the window holds all of it plus the next header (or the stream ends there),
 * and the largest MPEG audio frame is 1729 bytes (layer II, 384 kbit/s, 32 kHz).
 */
#define MP3_STREAM_BUF       4096
#define MP3_STREAM_MIN_AVAIL 2048

/* Stream mode: junk skipped without finding a frame before the stream counts as corrupt. */
#define MP3_MAX_JUNK_BYTES (64 * 1024)

#define ID3V2_HEADER_LEN 10

struct audio_mp3_reader {
    mp3dec_t dec;
    const uint8_t *buf;          /* memory mode: the clip; stream mode: window */
    size_t len;                  /* bytes valid in buf */
    size_t pos;                  /* next byte to decode */
    audio_stream_read_fn read;   /* NULL in memory mode */
    void *read_ctx;
    bool eof;                    /* no bytes beyond buf[len]; always true in memory mode */
    int16_t pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    size_t pcm_len;
    size_t pcm_pos;
    esp_err_t error;
    uint8_t window[MP3_STREAM_BUF];
};

audio_mp3_reader_t *audio_mp3_reader_create(void)
{
    return calloc(1, sizeof(audio_mp3_reader_t));
}

void audio_mp3_reader_destroy(audio_mp3_reader_t *reader)
{
    free(reader);
}

/* Full length of an ID3v2 tag starting at buf (needs ID3V2_HEADER_LEN bytes), 0 if there is none. */
static size_t id3v2_length(const uint8_t *buf, size_t len)
{
    if (len < ID3V2_HEADER_LEN || memcmp(buf, "ID3", 3) != 0) {
        return 0;
    }
    if ((buf[6] | buf[7] | buf[8] | buf[9]) & 0x80) {
        return 0; /* size bytes are not syncsafe: not a tag */
    }
    size_t size = ((size_t)buf[6] << 21) | ((size_t)buf[7] << 14) | ((size_t)buf[8] << 7) | buf[9];
    size += ID3V2_HEADER_LEN;
    if (buf[5] & 0x10) {
        size += ID3V2_HEADER_LEN; /* footer */
    }
    return size;
}

/*
 * Stream mode: keeps at least MP3_STREAM_MIN_AVAIL bytes ahead of pos unless the source has ended.
 * Moves the unread bytes to the front of the window and fills it up. False after a read error.
 */
static bool refill(audio_mp3_reader_t *r)
{
    if (r->read == NULL || r->eof || r->len - r->pos >= MP3_STREAM_MIN_AVAIL) {
        return true;
    }
    const size_t avail = r->len - r->pos;
    memmove(r->window, r->window + r->pos, avail);
    r->pos = 0;
    r->len = avail;
    while (r->len < sizeof(r->window)) {
        const size_t room = sizeof(r->window) - r->len;
        int n = r->read(r->read_ctx, r->window + r->len, room);
        if (n == 0) {
            r->eof = true;
            break;
        }
        if (n < 0 || (size_t)n > room) {
            r->error = ESP_FAIL;
            return false;
        }
        r->len += (size_t)n;
    }
    return true;
}

/* Skips n bytes, reading through the source in stream mode. Stops quietly at the end. */
static bool skip_bytes(audio_mp3_reader_t *r, size_t n)
{
    while (n > 0) {
        if (!refill(r)) {
            return false;
        }
        const size_t avail = r->len - r->pos;
        if (avail == 0) {
            return true; /* the tag claims more bytes than the stream has */
        }
        const size_t take = n < avail ? n : avail;
        r->pos += take;
        n -= take;
    }
    return true;
}

/* No frame in the window: skips what minimp3 scanned, keeping a tail that may start a frame. */
static bool skip_junk(audio_mp3_reader_t *r, int scanned, size_t *junk)
{
    const size_t avail = r->len - r->pos;
    size_t skip = scanned > 0 ? (size_t)scanned : 0;
    if (!r->eof) {
        /* a frame that starts in the last MP3_STREAM_MIN_AVAIL bytes may not be complete yet */
        const size_t limit = avail > MP3_STREAM_MIN_AVAIL ? avail - MP3_STREAM_MIN_AVAIL : 0;
        if (skip > limit) {
            skip = limit;
        }
        if (skip == 0) {
            skip = 1; /* always make progress */
        }
    }
    if (skip > avail) {
        skip = avail;
    }
    r->pos += skip;
    *junk += skip;
    if (r->read != NULL && *junk > MP3_MAX_JUNK_BYTES) {
        r->error = ESP_ERR_INVALID_RESPONSE;
        return false;
    }
    return true;
}

/* Decodes frames until one yields samples. Returns the sample count, 0 at the end, -1 on error. */
static int decode_next(audio_mp3_reader_t *r)
{
    int empty_frames = 0;
    size_t junk = 0;
    for (;;) {
        if (!refill(r)) {
            return -1;
        }
        const size_t avail = r->len - r->pos;
        if (avail == 0) {
            return 0;
        }
        mp3dec_frame_info_t info = {0}; /* minimp3 sets only frame_bytes when it finds no frame */
        const int chunk = avail > INT_MAX ? INT_MAX : (int)avail;
        const int samples = mp3dec_decode_frame(&r->dec, r->buf + r->pos, chunk, r->pcm, &info);
        if (info.hz == 0) {
            if (r->eof && info.frame_bytes <= 0) {
                return 0; /* no further frame */
            }
            if (!skip_junk(r, info.frame_bytes, &junk)) {
                return -1;
            }
            continue;
        }
        r->pos += (size_t)info.frame_bytes; /* always advances: no endless loop */

        if (samples > 0) {
            if (info.layer != 3 || info.channels != 1 || info.hz != AUDIO_SAMPLE_RATE_HZ) {
                r->error = ESP_ERR_NOT_SUPPORTED;
                return -1;
            }
            r->pcm_len = (size_t)samples;
            r->pcm_pos = 0;
            return samples;
        }
        if (info.layer != 3) {
            r->error = ESP_ERR_NOT_SUPPORTED; /* layer I or II */
            return -1;
        }
        if (++empty_frames > MP3_MAX_EMPTY_FRAMES) {
            r->error = ESP_ERR_INVALID_RESPONSE;
            return -1;
        }
    }
}

/* Common part of both opens: skips ID3v2 tags and decodes the first frame. */
static esp_err_t start(audio_mp3_reader_t *r)
{
    mp3dec_init(&r->dec);
    r->pcm_len = 0;
    r->pcm_pos = 0;
    r->error = ESP_OK;

    for (;;) {
        if (!refill(r)) {
            return r->error;
        }
        const size_t tag = id3v2_length(r->buf + r->pos, r->len - r->pos);
        if (tag == 0) {
            break;
        }
        if (!skip_bytes(r, tag)) {
            return r->error;
        }
    }

    const int samples = decode_next(r);
    if (samples < 0) {
        return r->error;
    }
    if (samples == 0) {
        r->error = ESP_ERR_INVALID_RESPONSE;
        return r->error;
    }
    return ESP_OK;
}

esp_err_t audio_mp3_open(audio_mp3_reader_t *r, const uint8_t *buf, size_t len)
{
    if (r == NULL || buf == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    r->buf = buf;
    r->len = len;
    r->pos = 0;
    r->read = NULL;
    r->read_ctx = NULL;
    r->eof = true;
    return start(r);
}

esp_err_t audio_mp3_open_stream(audio_mp3_reader_t *r, audio_stream_read_fn read, void *ctx)
{
    if (r == NULL || read == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    r->buf = r->window;
    r->len = 0;
    r->pos = 0;
    r->read = read;
    r->read_ctx = ctx;
    r->eof = false;
    return start(r);
}

int audio_mp3_read(void *ctx, int16_t *out, size_t max_samples)
{
    audio_mp3_reader_t *r = ctx;
    if (r == NULL || out == NULL || r->error != ESP_OK) {
        return -1;
    }
    size_t written = 0;
    while (written < max_samples) {
        if (r->pcm_pos >= r->pcm_len) {
            int samples = decode_next(r);
            if (samples < 0) {
                return written > 0 ? (int)written : -1; /* the error stays set for the next call */
            }
            if (samples == 0) {
                break;
            }
        }
        size_t n = r->pcm_len - r->pcm_pos;
        if (n > max_samples - written) {
            n = max_samples - written;
        }
        memcpy(out + written, r->pcm + r->pcm_pos, n * sizeof(int16_t));
        r->pcm_pos += n;
        written += n;
    }
    return (int)written;
}

esp_err_t audio_mp3_last_error(const audio_mp3_reader_t *reader)
{
    return reader == NULL ? ESP_ERR_INVALID_ARG : reader->error;
}
