#pragma once

#include "audio_sink.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int bclk_gpio;
    int ws_gpio;
    int dout_gpio;
} audio_i2s_pins_t;

/**
 * Creates the I2S output (standard Philips format, 16 kHz, 16-bit stereo) and starts it.
 * DMA buffers clear themselves after sending, so the output carries zeros whenever no audio is
 * written: it is silent from power-on and never repeats the end of an old clip.
 */
esp_err_t audio_i2s_sink_create(const audio_i2s_pins_t *pins, audio_sink_t **out_sink);

#ifdef __cplusplus
}
#endif
