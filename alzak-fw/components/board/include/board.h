#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * M5Stack Atom Echo / Atom Voice C008-C pinout (plan §3).
 * GPIO 19, 22, 23 and 33 belong to the internal audio.
 */
#define BOARD_I2S_BCLK_GPIO 19 /* NS4168 BCLK */
#define BOARD_I2S_WS_GPIO   33 /* NS4168 LRCK, shared with the microphone clock */
#define BOARD_I2S_DOUT_GPIO 22 /* NS4168 DATA */
#define BOARD_MIC_DATA_GPIO 23 /* SPM1423 DATA: reserved, never initialised */
#define BOARD_LED_GPIO      27 /* SK6812 RGB LED: optional, unused */
#define BOARD_BUTTON_GPIO   39 /* user button */

#define BOARD_EXPECTED_FLASH_BYTES (4u * 1024u * 1024u)

typedef enum {
    BOARD_BUTTON_PRESSED,
    BOARD_BUTTON_RELEASED,
    BOARD_BUTTON_LONG_PRESS, /* once per press, while still held for CONFIG_ALZAK_BUTTON_LONG_PRESS_MS */
} board_button_event_t;

/**
 * Called from the button task. held_ms is the press duration for BOARD_BUTTON_RELEASED and
 * BOARD_BUTTON_LONG_PRESS, 0 for BOARD_BUTTON_PRESSED. A long press still ends with RELEASED.
 */
typedef void (*board_button_cb_t)(board_button_event_t event, uint32_t held_ms, void *ctx);

/**
 * Logs the chip model, revision, cores and flash size.
 * Returns false and logs a warning when they do not match the Atom Echo (ESP32, 4 MB flash).
 */
bool board_check_hardware(void);

/**
 * Starts the debounced button task. The button is ignored until it has been seen
 * released once, so a held or stuck button at power-on never triggers anything.
 */
esp_err_t board_button_start(board_button_cb_t cb, void *ctx);

#ifdef __cplusplus
}
#endif
