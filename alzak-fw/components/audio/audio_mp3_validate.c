/*
 * Upload check for MP3 files (plan §5): walks the 4-byte MPEG frame headers through a small
 * window instead of decoding, because it runs in the HTTP server task (minimp3 would need about
 * 16 KiB of stack). Frame sizes follow minimp3, so a file that passes is one the player can decode.
 */
#include <stdbool.h>
#include <string.h>
#include "audio_mp3.h"
#include "audio_sink.h"

#define VALIDATE_BUF      512         /* the window, on the caller's stack */
#define ID3V2_HEADER_LEN  10
#define ID3V1_LEN         128
#define MAX_LEADING_JUNK  (16 * 1024) /* bytes between the ID3v2 tags and the first frame */

typedef struct {
    audio_stream_read_fn read;
    void *ctx;
    size_t len;
    size_t pos;
    size_t dropped;   /* bytes before buf[0]: the stream offset of buf[pos] is dropped + pos */
    bool eof;
    bool failed;
    uint8_t buf[VALIDATE_BUF];
} vstream_t;

typedef struct {
    uint8_t version;      /* header bits: 0 MPEG-2.5, 2 MPEG-2, 3 MPEG-1 */
    uint8_t layer;        /* 1, 2 or 3 */
    bool mono;
    uint32_t hz;
    uint32_t frame_bytes; /* including the header and padding */
} mpeg_header_t;

/* kbit/s by [MPEG-2 or 2.5][layer - 1][bitrate index], index 0 (free format) is not supported */
static const uint16_t BITRATE_KBPS[2][3][15] = {
    {
        {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
        {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
        {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},
    },
    {
        {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256},
        {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},
        {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160},
    },
};

static const uint32_t SAMPLE_RATE_HZ[3] = {44100, 48000, 32000};

/* Makes at least need bytes available unless the stream ends. Returns the bytes available. */
static size_t vs_fill(vstream_t *s, size_t need)
{
    size_t avail = s->len - s->pos;
    if (avail >= need || s->eof) {
        return avail;
    }
    memmove(s->buf, s->buf + s->pos, avail);
    s->dropped += s->pos;
    s->pos = 0;
    s->len = avail;
    while (s->len < sizeof(s->buf) && !s->eof) {
        const size_t room = sizeof(s->buf) - s->len;
        const int n = s->read(s->ctx, s->buf + s->len, room);
        if (n == 0) {
            s->eof = true;
        } else if (n < 0 || (size_t)n > room) {
            s->failed = true;
            s->eof = true;
        } else {
            s->len += (size_t)n;
        }
    }
    return s->len - s->pos;
}

/* Skips n bytes. False if the stream ended first. */
static bool vs_skip(vstream_t *s, size_t n)
{
    while (n > 0) {
        const size_t avail = vs_fill(s, 1);
        if (avail == 0) {
            return false;
        }
        const size_t take = n < avail ? n : avail;
        s->pos += take;
        n -= take;
    }
    return true;
}

static size_t vs_offset(const vstream_t *s)
{
    return s->dropped + s->pos;
}

/* Same validity rules as minimp3's hdr_valid(), plus a known bitrate. */
static bool parse_header(const uint8_t *h, mpeg_header_t *out)
{
    if (h[0] != 0xFF || (h[1] & 0xE0) != 0xE0) {
        return false;
    }
    const unsigned version = (h[1] >> 3) & 3;
    const unsigned layer_bits = (h[1] >> 1) & 3;
    const unsigned bitrate_index = h[2] >> 4;
    const unsigned rate_index = (h[2] >> 2) & 3;
    if (version == 1 || layer_bits == 0 || bitrate_index == 0 || bitrate_index == 15 || rate_index == 3) {
        return false;
    }
    if (version == 0 && layer_bits != 1) {
        return false; /* MPEG-2.5 exists only for layer III */
    }
    const unsigned layer = 4 - layer_bits;
    const bool lsf = version != 3;
    const uint32_t hz = SAMPLE_RATE_HZ[rate_index] >> (version == 3 ? 0 : (version == 2 ? 1 : 2));
    const uint32_t kbps = BITRATE_KBPS[lsf][layer - 1][bitrate_index];
    const uint32_t samples = layer == 1 ? 384 : ((layer == 3 && lsf) ? 576 : 1152);
    uint32_t bytes = samples * kbps * 125 / hz;
    if (layer == 1) {
        bytes &= ~3u;
    }
    if (h[2] & 0x02) {
        bytes += layer == 1 ? 4 : 1;
    }
    if (bytes < 4) {
        return false;
    }
    out->version = (uint8_t)version;
    out->layer = (uint8_t)layer;
    out->mono = ((h[3] >> 6) & 3) == 3;
    out->hz = hz;
    out->frame_bytes = bytes;
    return true;
}

/* Two frames of one stream: what minimp3 compares to accept a frame (not the channel mode). */
static bool same_stream(const mpeg_header_t *a, const mpeg_header_t *b)
{
    return a->version == b->version && a->layer == b->layer && a->hz == b->hz;
}

static bool supported(const mpeg_header_t *h)
{
    return h->layer == 3 && h->version != 0 && h->mono && h->hz == AUDIO_SAMPLE_RATE_HZ;
}

/* Recognisable containers of other formats. */
static bool other_container(const uint8_t *p, size_t n)
{
    if (n >= 4 && (memcmp(p, "RIFF", 4) == 0 || memcmp(p, "OggS", 4) == 0 || memcmp(p, "fLaC", 4) == 0)) {
        return true;
    }
    return n >= 8 && memcmp(p + 4, "ftyp", 4) == 0; /* MP4 / M4A */
}

static size_t id3v2_length(const uint8_t *p, size_t n)
{
    if (n < ID3V2_HEADER_LEN || memcmp(p, "ID3", 3) != 0 || ((p[6] | p[7] | p[8] | p[9]) & 0x80)) {
        return 0;
    }
    size_t size = ((size_t)p[6] << 21) | ((size_t)p[7] << 14) | ((size_t)p[8] << 7) | p[9];
    return size + ID3V2_HEADER_LEN + ((p[5] & 0x10) ? ID3V2_HEADER_LEN : 0);
}

/* "TAG" followed by exactly the rest of an ID3v1 tag. */
static bool at_id3v1(vstream_t *s)
{
    if (vs_fill(s, 3) < 3 || memcmp(s->buf + s->pos, "TAG", 3) != 0) {
        return false;
    }
    return vs_skip(s, ID3V1_LEN) && vs_fill(s, 1) == 0 && !s->failed;
}

esp_err_t audio_mp3_validate_stream(audio_stream_read_fn read, void *ctx)
{
    if (read == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    vstream_t s = {.read = read, .ctx = ctx};

    size_t avail = vs_fill(&s, 12);
    if (other_container(s.buf + s.pos, avail)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    for (;;) {
        avail = vs_fill(&s, ID3V2_HEADER_LEN); /* first: it may move the window */
        const size_t tag = id3v2_length(s.buf + s.pos, avail);
        if (tag == 0) {
            break;
        }
        if (!vs_skip(&s, tag)) {
            return s.failed ? ESP_FAIL : ESP_ERR_INVALID_RESPONSE;
        }
    }

    /*
     * frames counts complete frames in a row. The first one is only a candidate (random bytes can
     * look like a header) until the next header matches it or the file ends right after it.
     */
    const size_t audio_start = vs_offset(&s);
    mpeg_header_t first = {0};
    uint32_t frames = 0;
    for (;;) {
        avail = vs_fill(&s, 4);
        if (s.failed) {
            return ESP_FAIL;
        }
        if (avail == 0) {
            break; /* clean end after the last frame */
        }
        if (avail < 4 && frames > 0) {
            break; /* the stream ends inside a last header: cut off like a last frame */
        }
        mpeg_header_t h;
        if (avail >= 4 && parse_header(s.buf + s.pos, &h) && (frames == 0 || same_stream(&first, &h))) {
            if (frames == 0) {
                first = h;
            } else if (!supported(&first) || !supported(&h)) {
                return ESP_ERR_NOT_SUPPORTED; /* matching frames: a real stream of another format */
            }
            if (!vs_skip(&s, h.frame_bytes)) {
                if (s.failed) {
                    return ESP_FAIL;
                }
                if (frames == 0) {
                    return ESP_ERR_INVALID_RESPONSE; /* only a cut-off candidate */
                }
                break; /* cut-off last frame: minimp3 drops it */
            }
            frames++;
            continue;
        }
        if (frames > 0 && at_id3v1(&s)) {
            break;
        }
        if (s.failed) {
            return ESP_FAIL;
        }
        if (frames >= 2) {
            return ESP_ERR_INVALID_RESPONSE; /* garbage inside the stream */
        }
        /* junk, or the candidate was not a frame: search on */
        frames = 0;
        s.pos++;
        if (vs_offset(&s) - audio_start > MAX_LEADING_JUNK) {
            return ESP_ERR_INVALID_RESPONSE;
        }
    }

    if (frames == 0) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    return supported(&first) ? ESP_OK : ESP_ERR_NOT_SUPPORTED;
}

esp_err_t audio_mp3_validate_file(const char *path)
{
    audio_file_stream_t file;
    esp_err_t err = audio_file_stream_open(&file, path);
    if (err != ESP_OK) {
        return err;
    }
    err = audio_mp3_validate_stream(audio_file_stream_read, &file);
    audio_file_stream_close(&file);
    return err;
}
