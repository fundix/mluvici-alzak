#include "audio_i2s_sink.h"

#include <stdbool.h>
#include <stdlib.h>
#include "driver/i2s_std.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "sdkconfig.h"

static const char *TAG = "audio_i2s";

typedef struct {
    audio_sink_t base; /* must stay first */
    i2s_chan_handle_t tx;
    volatile bool playing;
    volatile uint32_t underruns;
} i2s_sink_t;

/* The DMA finished a buffer while no new audio was queued: an audible gap if a clip is playing. */
static IRAM_ATTR bool on_send_q_ovf(i2s_chan_handle_t handle, i2s_event_data_t *event, void *user_ctx)
{
    (void)handle;
    (void)event;
    i2s_sink_t *sink = user_ctx;
    if (sink->playing) {
        sink->underruns++;
    }
    return false;
}

static esp_err_t sink_write(audio_sink_t *base, const int16_t *frames, size_t frame_count, uint32_t timeout_ms)
{
    i2s_sink_t *sink = (i2s_sink_t *)base;
    const size_t bytes = frame_count * 2 * sizeof(int16_t);
    size_t written = 0;
    esp_err_t err = i2s_channel_write(sink->tx, frames, bytes, &written, timeout_ms);
    if (err == ESP_OK && written != bytes) {
        err = ESP_ERR_TIMEOUT;
    }
    return err;
}

static void sink_set_playing(audio_sink_t *base, bool playing)
{
    ((i2s_sink_t *)base)->playing = playing;
}

static uint32_t sink_underruns(audio_sink_t *base)
{
    return ((i2s_sink_t *)base)->underruns;
}

static esp_err_t configure(i2s_sink_t *sink, const audio_i2s_pins_t *pins)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = CONFIG_ALZAK_AUDIO_DMA_DESC_NUM;
    chan_cfg.dma_frame_num = CONFIG_ALZAK_AUDIO_DMA_FRAME_NUM;
    chan_cfg.auto_clear_after_cb = true; /* send zeros whenever nothing new was written */

    esp_err_t err = i2s_new_channel(&chan_cfg, &sink->tx, NULL);
    if (err != ESP_OK) {
        return err;
    }

    const i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE_HZ),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = pins->bclk_gpio,
            .ws = pins->ws_gpio,
            .dout = pins->dout_gpio,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    err = i2s_channel_init_std_mode(sink->tx, &std_cfg);
    if (err != ESP_OK) {
        return err;
    }

    const i2s_event_callbacks_t callbacks = {
        .on_send_q_ovf = on_send_q_ovf,
    };
    err = i2s_channel_register_event_callback(sink->tx, &callbacks, sink);
    if (err != ESP_OK) {
        return err;
    }

    /* Fill every DMA buffer with zeros so the amplifier gets silence from the first clock. */
    static const int16_t zeros[64] = {0};
    size_t loaded = 0;
    do {
        err = i2s_channel_preload_data(sink->tx, zeros, sizeof(zeros), &loaded);
    } while (err == ESP_OK && loaded == sizeof(zeros));
    if (err != ESP_OK) {
        return err;
    }

    return i2s_channel_enable(sink->tx);
}

esp_err_t audio_i2s_sink_create(const audio_i2s_pins_t *pins, audio_sink_t **out_sink)
{
    if (pins == NULL || out_sink == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    i2s_sink_t *sink = calloc(1, sizeof(*sink));
    if (sink == NULL) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = configure(sink, pins);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2S setup failed: %s", esp_err_to_name(err));
        if (sink->tx != NULL) {
            i2s_del_channel(sink->tx);
        }
        free(sink);
        return err;
    }

    sink->base.write = sink_write;
    sink->base.set_playing = sink_set_playing;
    sink->base.underruns = sink_underruns;
    sink->base.flush_frames = (size_t)CONFIG_ALZAK_AUDIO_DMA_DESC_NUM * CONFIG_ALZAK_AUDIO_DMA_FRAME_NUM;
    *out_sink = &sink->base;

    ESP_LOGI(TAG, "I2S out: BCLK %d, WS %d, DOUT %d, %d Hz, DMA %d x %d frames",
             pins->bclk_gpio, pins->ws_gpio, pins->dout_gpio, AUDIO_SAMPLE_RATE_HZ,
             CONFIG_ALZAK_AUDIO_DMA_DESC_NUM, CONFIG_ALZAK_AUDIO_DMA_FRAME_NUM);
    return ESP_OK;
}
