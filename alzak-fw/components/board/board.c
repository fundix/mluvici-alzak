#include "board.h"

#include <inttypes.h>
#include "driver/gpio.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

static const char *TAG = "board";

#define BUTTON_POLL_MS          10
#define BUTTON_DEBOUNCE_SAMPLES 3 /* 30 ms of stable level */
#define BUTTON_TASK_STACK       3072
#define BUTTON_TASK_PRIORITY    5

static board_button_cb_t s_button_cb;
static void *s_button_ctx;
static TaskHandle_t s_button_task;

bool board_check_hardware(void)
{
    esp_chip_info_t chip;
    esp_chip_info(&chip);

    uint32_t flash_bytes = 0;
    esp_err_t err = esp_flash_get_physical_size(NULL, &flash_bytes);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "cannot read flash size: %s", esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "board %s: chip %s rev v%d.%d, %d cores, flash %" PRIu32 " KiB", BOARD_NAME,
             chip.model == CHIP_ESP32 ? "ESP32" : (chip.model == CHIP_ESP32C3 ? "ESP32-C3" : "unknown"),
             chip.revision / 100, chip.revision % 100, chip.cores, flash_bytes / 1024);

    bool ok = chip.model == BOARD_CHIP_MODEL && err == ESP_OK && flash_bytes == BOARD_EXPECTED_FLASH_BYTES;
    if (!ok) {
        ESP_LOGW(TAG, "hardware differs from %s with 4 MB flash: check the pinout before connecting audio",
                 BOARD_NAME);
    }
    return ok;
}

static bool button_raw_pressed(void)
{
    int level = gpio_get_level(BOARD_BUTTON_GPIO);
#if CONFIG_ALZAK_BUTTON_ACTIVE_LOW
    return level == 0;
#else
    return level != 0;
#endif
}

static void button_task(void *arg)
{
    (void)arg;
    bool stable_pressed = true; /* assume pressed until a release is seen */
    bool armed = false;
    bool last_raw = button_raw_pressed();
    int same_count = 0;
    TickType_t pressed_at = 0;
    bool long_sent = false;

    for (;;) {
        bool raw = button_raw_pressed();
        if (raw == last_raw) {
            if (same_count < BUTTON_DEBOUNCE_SAMPLES) {
                same_count++;
            }
        } else {
            last_raw = raw;
            same_count = 0;
        }

        if (same_count == BUTTON_DEBOUNCE_SAMPLES && raw != stable_pressed) {
            stable_pressed = raw;
            TickType_t now = xTaskGetTickCount();
            if (!armed) {
                if (!stable_pressed) {
                    armed = true;
                    ESP_LOGI(TAG, "button ready");
                }
            } else if (stable_pressed) {
                pressed_at = now;
                long_sent = false;
                s_button_cb(BOARD_BUTTON_PRESSED, 0, s_button_ctx);
            } else {
                uint32_t held_ms = (uint32_t)((now - pressed_at) * portTICK_PERIOD_MS);
                s_button_cb(BOARD_BUTTON_RELEASED, held_ms, s_button_ctx);
            }
        }

        if (armed && stable_pressed && !long_sent) {
            uint32_t held_ms = (uint32_t)((xTaskGetTickCount() - pressed_at) * portTICK_PERIOD_MS);
            if (held_ms >= CONFIG_ALZAK_BUTTON_LONG_PRESS_MS) {
                long_sent = true;
                s_button_cb(BOARD_BUTTON_LONG_PRESS, held_ms, s_button_ctx);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(BUTTON_POLL_MS));
    }
}

esp_err_t board_button_start(board_button_cb_t cb, void *ctx)
{
    if (cb == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_button_task != NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    const gpio_config_t io = {
        .pin_bit_mask = 1ULL << BOARD_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = BOARD_BUTTON_PULLUP ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) {
        return err;
    }

    s_button_cb = cb;
    s_button_ctx = ctx;
    if (xTaskCreate(button_task, "button", BUTTON_TASK_STACK, NULL, BUTTON_TASK_PRIORITY, &s_button_task) != pdPASS) {
        s_button_task = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
