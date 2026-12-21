/*
 * Alzak firmware: play a sound on request over the network, from the web page or a Bluetooth button.
 * Startup: storage (NVS, LittleFS) → audio engine → player → Bluetooth button (if switched on,
 * otherwise its memory goes back to the heap) → Wi-Fi → HTTP API → button → console.
 * Nothing plays at power-on (plan §8).
 * Button: short press plays a random sound, or stops while one plays; held 8 s opens the service mode.
 * Serial console (115200 baud): see "help"; "secrets" hands the credentials to the administrator.
 */
#include <stddef.h>
#include "admin_cmds.h"
#include "audio_engine.h"
#include "audio_i2s_sink.h"
#include "audio_mp3.h"
#include "ble_actions.h"
#include "board.h"
#include "bt_hid.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fw_update.h"
#include "m0_console.h"
#include "network.h"
#include "player.h"
#include "storage.h"
#include "web.h"

static const char *TAG = "alzak";

#define BUTTON_SHORT_PRESS_MAX_MS 1500

_Static_assert(PLAYER_ID_MAX == STORAGE_ID_MAX, "player and storage use the same sound ids");

extern const uint8_t test_phrase_mp3_start[] asm("_binary_test_phrase_mp3_start");
extern const uint8_t test_phrase_mp3_end[] asm("_binary_test_phrase_mp3_end");
extern const uint8_t test_phrase_wav_start[] asm("_binary_test_phrase_wav_start");
extern const uint8_t test_phrase_wav_end[] asm("_binary_test_phrase_wav_end");

void m0_test_clip(audio_format_t format, audio_clip_t *clip)
{
    if (format == AUDIO_FORMAT_WAV) {
        *clip = (audio_clip_t){
            .name = "test_phrase.wav",
            .format = AUDIO_FORMAT_WAV,
            .data = test_phrase_wav_start,
            .len = (size_t)(test_phrase_wav_end - test_phrase_wav_start),
        };
    } else {
        *clip = (audio_clip_t){
            .name = "test_phrase.mp3",
            .format = AUDIO_FORMAT_MP3,
            .data = test_phrase_mp3_start,
            .len = (size_t)(test_phrase_mp3_end - test_phrase_mp3_start),
        };
    }
}

/* ---- Player wiring: the player drives the audio engine through these ---- */

static esp_err_t op_play(const char *sound_id, void *ctx)
{
    (void)ctx;
    char path[STORAGE_PATH_MAX];
    esp_err_t err = storage_sound_path(sound_id, path, sizeof(path));
    if (err != ESP_OK) {
        return err;
    }
    const audio_clip_t clip = {
        .name = sound_id, /* the engine copies name and path */
        .format = AUDIO_FORMAT_MP3,
        .path = path,
    };
    return audio_engine_play(&clip);
}

static void op_stop(void *ctx)
{
    (void)ctx;
    audio_engine_stop();
}

static bool op_exists(const char *sound_id, void *ctx)
{
    (void)ctx;
    storage_sound_t sound;
    return storage_sound_get(sound_id, &sound) == ESP_OK;
}

static size_t op_list(const char *category, char (*ids)[PLAYER_ID_MAX + 1], size_t max, void *ctx)
{
    (void)ctx;
    return storage_sound_ids(category, ids, max);
}

static int64_t op_now_ms(void *ctx)
{
    (void)ctx;
    return esp_timer_get_time() / 1000;
}

/* Audio task, engine idle again: the player may start the next request from here. */
static void on_clip_done(const char *name, audio_engine_outcome_t outcome, esp_err_t err, void *ctx)
{
    (void)err;
    (void)ctx;
    player_clip_done(name, outcome == AUDIO_ENGINE_COMPLETED);
}

/* Upload check run by storage before a new sound replaces the old one. */
static esp_err_t validate_upload(const char *path, void *ctx)
{
    (void)ctx;
    return audio_mp3_validate_file(path);
}

/* ---- Button ---- */

static void button_short_press(void)
{
    player_info_t info;
    player_get_info(&info);
    if (info.playing || audio_engine_get_state() == AUDIO_ENGINE_PLAYING) {
        ESP_LOGI(TAG, "button: stop");
        player_stop();
        audio_engine_stop(); /* also a console test clip */
        return;
    }

    player_result_t r = player_play_category(NULL, PLAYER_PRIORITY_NORMAL);
    if (r.status == PLAYER_QUEUED) {
        ESP_LOGI(TAG, "button: play %s", r.id);
    } else if (r.status == PLAYER_ERR_NOT_FOUND) {
        /* Empty library: the built-in test phrase keeps the button useful on a fresh device. */
        audio_clip_t clip;
        m0_test_clip(AUDIO_FORMAT_MP3, &clip);
        esp_err_t err = audio_engine_play(&clip);
        ESP_LOGI(TAG, "button: empty library, test phrase: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "button: %s", admin_player_status_name(r.status));
    }
}

static void on_button(board_button_event_t event, uint32_t held_ms, void *ctx)
{
    (void)ctx;
    if (event == BOARD_BUTTON_LONG_PRESS) {
        esp_err_t err = network_enter_service_mode();
        ESP_LOGI(TAG, "button: service mode %s", err == ESP_OK ? "open" : esp_err_to_name(err));
    } else if (event == BOARD_BUTTON_RELEASED && held_ms < BUTTON_SHORT_PRESS_MAX_MS) {
        button_short_press();
    }
}

/* ---- Startup ---- */

/* Returns true when the audio engine and the player run (self-test after an update). */
static bool start_audio(const storage_settings_t *settings)
{
    audio_sink_t *sink = NULL;
    const audio_i2s_pins_t pins = {
        .bclk_gpio = BOARD_I2S_BCLK_GPIO,
        .ws_gpio = BOARD_I2S_WS_GPIO,
        .dout_gpio = BOARD_I2S_DOUT_GPIO,
    };
    esp_err_t err = audio_i2s_sink_create(&pins, &sink);
    if (err == ESP_OK) {
        audio_engine_config_t cfg = AUDIO_ENGINE_CONFIG_DEFAULT(sink);
        cfg.volume_pct = settings->volume_pct;
        cfg.on_done = on_clip_done;
        err = audio_engine_start(&cfg);
    }
    const bool audio_ok = err == ESP_OK;
    if (!audio_ok) {
        ESP_LOGE(TAG, "audio unavailable: %s", esp_err_to_name(err));
    }

    const player_ops_t ops = {
        .play = op_play,
        .stop = op_stop,
        .exists = op_exists,
        .list = op_list,
        .now_ms = op_now_ms,
    };
    err = player_init(&ops, settings->muted);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "player unavailable: %s", esp_err_to_name(err));
    }
    return audio_ok && err == ESP_OK;
}

/* Bluetooth button (plan M2a): off by default. Off, the firmware gives the Bluetooth memory back
   to the heap; switching it on (console "btn on", PATCH /settings) needs a restart. */
static void start_bluetooth(const storage_settings_t *settings)
{
    if (!settings->bt_keyboard_enabled) {
        if (bt_hid_release_memory() == ESP_OK) {
            ESP_LOGI(TAG, "Bluetooth controls off: their memory is back in the heap");
        }
        return;
    }
    ble_actions_load();
    esp_err_t err = bt_hid_button_start(ble_actions_run, NULL);
    if (err == ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGW(TAG, "Bluetooth controls are on, but this firmware is built without them");
    } else if (err != ESP_OK) {
        ESP_LOGE(TAG, "Bluetooth button unavailable: %s", esp_err_to_name(err));
    }
}

void app_main(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(TAG, "Alzak firmware %s, ESP-IDF %s", app->version, app->idf_ver);
    board_check_hardware();

    esp_err_t err = storage_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "storage: %s", esp_err_to_name(err));
    }
    const bool storage_ok = err == ESP_OK && storage_sounds_available();
    if (!storage_sounds_available()) {
        ESP_LOGW(TAG, "sound library unavailable: the button plays only the built-in test phrase");
    }
    storage_settings_t settings = {.volume_pct = CONFIG_ALZAK_AUDIO_DEFAULT_VOLUME};
    if (storage_settings_load(&settings) != ESP_OK) {
        ESP_LOGW(TAG, "settings unavailable, using defaults");
    }
    storage_set_validator(validate_upload, NULL);

    const bool audio_ok = start_audio(&settings);
    start_bluetooth(&settings);

    err = network_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi unavailable: %s", esp_err_to_name(err));
    }
    static const web_button_hooks_t button_hooks = {
        .get = ble_actions_get, .set = ble_actions_set_all, .sound_renamed = ble_actions_sound_renamed};
    web_set_button_hooks(&button_hooks);
    err = web_start();
    const bool web_ok = err == ESP_OK;
    if (!web_ok) {
        ESP_LOGE(TAG, "HTTP API unavailable: %s", esp_err_to_name(err));
    }
    /* Plan M3: an updated image stays only when NVS and the sound library, audio, the player and
       the HTTP server (the next update comes through it) started. Wi-Fi does not count: the
       office network may just be down. Images flashed over USB are not affected. */
    fw_update_confirm(storage_ok && audio_ok && web_ok);

    err = board_button_start(on_button, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "button unavailable: %s", esp_err_to_name(err));
    }

    m0_console_start();
}
