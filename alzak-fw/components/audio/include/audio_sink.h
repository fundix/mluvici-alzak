#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The only output format: 16 kHz, 16-bit, stereo frames with the mono signal in both channels. */
#define AUDIO_SAMPLE_RATE_HZ 16000

typedef struct audio_sink audio_sink_t;

/** Output of the audio engine. The engine is its only writer. */
struct audio_sink {
    /** Writes frame_count interleaved stereo frames, blocking up to timeout_ms. */
    esp_err_t (*write)(audio_sink_t *sink, const int16_t *frames, size_t frame_count, uint32_t timeout_ms);
    /** Optional: tells the sink that a clip starts or ends, so it counts underruns only while audio plays. */
    void (*set_playing)(audio_sink_t *sink, bool playing);
    /** Optional: underruns counted while playing. */
    uint32_t (*underruns)(audio_sink_t *sink);
    /** Frames of silence that push the last samples out of the output buffer after a clip. */
    size_t flush_frames;
};

#ifdef __cplusplus
}
#endif
