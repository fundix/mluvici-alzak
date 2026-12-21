#pragma once

/*
 * Persistent data of the Alzak firmware (plan §5, §7).
 *  - NVS namespace "alzak": settings, Wi-Fi credentials, generated secrets.
 *  - LittleFS on the "audio" partition, mounted at STORAGE_MOUNT_POINT: the sound library.
 * All functions are thread-safe. Secrets and Wi-Fi passwords are never logged.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define STORAGE_MOUNT_POINT      "/audio"
#define STORAGE_ID_MAX           48  /* ^[a-z0-9_-]{1,48}$ */
#define STORAGE_CATEGORY_MAX     32  /* ^[a-z0-9_-]{1,32}$ */
#define STORAGE_TITLE_MAX        64  /* UTF-8 bytes, no control characters */
#define STORAGE_PATH_MAX         80
#define STORAGE_MAX_SOUNDS       64
#define STORAGE_DEFAULT_CATEGORY "default"

#define STORAGE_WIFI_SSID_MAX     32
#define STORAGE_WIFI_PASSWORD_MAX 64
#define STORAGE_SECRET_MAX        64 /* buffers hold STORAGE_SECRET_MAX + 1 bytes */

/**
 * Opens NVS and mounts LittleFS. LittleFS is formatted only when the partition is blank
 * (never written, all 0xFF); any other mount error leaves the sounds unavailable
 * (storage_sounds_available() is false) and never formats automatically (plan §5).
 * Removes leftovers of interrupted uploads and rebuilds a consistent catalog.
 */
esp_err_t storage_init(void);

/** True when LittleFS is mounted and the sound library can be used. */
bool storage_sounds_available(void);

/** Explicit administrator action: formats LittleFS and deletes every sound. */
esp_err_t storage_format_sounds(void);

/* ---- Settings (NVS) ---- */

typedef struct {
    uint8_t volume_pct;       /* 0-100, default CONFIG_ALZAK_AUDIO_DEFAULT_VOLUME */
    bool muted;               /* default false */
    bool bt_keyboard_enabled; /* default false (M2a) */
} storage_settings_t;

/** Loads the settings; missing keys get their defaults. */
esp_err_t storage_settings_load(storage_settings_t *out);

/** Writes only the fields that differ from the stored ones. Call once per finished change. */
esp_err_t storage_settings_save(const storage_settings_t *settings);

/* ---- Wi-Fi credentials (NVS) ---- */

typedef struct {
    char ssid[STORAGE_WIFI_SSID_MAX + 1];
    char password[STORAGE_WIFI_PASSWORD_MAX + 1]; /* empty for an open network */
} storage_wifi_t;

/** ESP_ERR_NOT_FOUND when no credentials are stored. */
esp_err_t storage_wifi_get(storage_wifi_t *out);

/** ESP_ERR_INVALID_ARG for an empty SSID or a password of 1-7 characters. */
esp_err_t storage_wifi_set(const storage_wifi_t *creds);

esp_err_t storage_wifi_clear(void);

/* ---- Secrets (NVS), created with the hardware RNG on first use ---- */

typedef enum {
    STORAGE_SECRET_PLAYER_TOKEN,    /* API token: status, sounds, play, stop, volume and mute */
    STORAGE_SECRET_ADMIN_TOKEN,     /* API token: everything */
    STORAGE_SECRET_SOFTAP_PASSWORD, /* WPA2 password of the setup access point */
} storage_secret_t;

/**
 * Copies the secret into out, creating and storing it first if it is missing.
 * Tokens: 32 lowercase hex characters (128 bits). SoftAP password: 12 characters
 * from an alphabet without look-alikes (no 0/O, 1/l/I).
 */
esp_err_t storage_secret_get(storage_secret_t which, char *out, size_t out_len);

/** Replaces the secret with a new random value. */
esp_err_t storage_secret_regenerate(storage_secret_t which);

/* ---- Bluetooth button and its actions (NVS, plan M2a) ---- */

#define STORAGE_BTN_KEY_LEN 16

typedef struct {
    uint8_t mac[6];                   /* display order, as printed */
    bool has_key;
    uint8_t key[STORAGE_BTN_KEY_LEN]; /* BTHome AES-CCM key: never logged or shown */
} storage_ble_button_t;

/** ESP_ERR_NOT_FOUND when no button is bound. */
esp_err_t storage_ble_button_get(storage_ble_button_t *out);
esp_err_t storage_ble_button_set(const storage_ble_button_t *button);
esp_err_t storage_ble_button_clear(void);

typedef enum {
    STORAGE_BTN_PRESS,
    STORAGE_BTN_DOUBLE,
    STORAGE_BTN_TRIPLE,
    STORAGE_BTN_LONG,
    STORAGE_BTN_EVENTS,
} storage_btn_event_t;

typedef enum {
    STORAGE_BTN_ACTION_NONE,
    STORAGE_BTN_ACTION_PLAY,   /* arg: sound id */
    STORAGE_BTN_ACTION_RANDOM, /* arg: category, "" = whole library */
} storage_btn_action_t;

typedef struct {
    uint8_t action; /* storage_btn_action_t */
    char arg[STORAGE_ID_MAX + 1];
} storage_btn_binding_t;

/** ESP_ERR_NOT_FOUND when no mapping was saved or it is unreadable: the caller uses its defaults. */
esp_err_t storage_btn_map_get(storage_btn_binding_t map[STORAGE_BTN_EVENTS]);

/** ESP_ERR_INVALID_ARG for an unknown action, or an invalid id or category. */
esp_err_t storage_btn_map_set(const storage_btn_binding_t map[STORAGE_BTN_EVENTS]);

/* ---- Sound library (LittleFS) ---- */

typedef struct {
    char id[STORAGE_ID_MAX + 1];
    char title[STORAGE_TITLE_MAX + 1];
    char category[STORAGE_CATEGORY_MAX + 1];
    uint32_t size_bytes;
} storage_sound_t;

bool storage_id_valid(const char *id);
bool storage_category_valid(const char *category);
bool storage_title_valid(const char *title);

/** ESP_ERR_NOT_FOUND for an unknown id. */
esp_err_t storage_sound_get(const char *id, storage_sound_t *out);

/** Copies up to max sounds sorted by id; *total is the number of sounds in the library. */
esp_err_t storage_sound_list(storage_sound_t *out, size_t max, size_t *total);

/** Copies the ids of the sounds in category (all sounds if category is NULL), sorted. Returns the count copied. */
size_t storage_sound_ids(const char *category, char (*ids)[STORAGE_ID_MAX + 1], size_t max);

/** Copies the non-empty categories in alphabetical order. Returns the count copied. */
size_t storage_categories(char (*out)[STORAGE_CATEGORY_MAX + 1], size_t max);

/** Absolute path of the sound's MP3 file, derived from the validated id. */
esp_err_t storage_sound_path(const char *id, char *path, size_t path_len);

/** ESP_ERR_NOT_FOUND for an unknown id. */
esp_err_t storage_sound_delete(const char *id);

/**
 * Gives a sound a new id, title or category without a new upload; NULL keeps that field.
 * The caller makes sure the sound does not play (its data file cannot be renamed while open).
 * ESP_ERR_INVALID_ARG: bad value. ESP_ERR_NOT_FOUND: unknown id. ESP_ERR_NOT_ALLOWED: new_id
 * belongs to another sound. ESP_ERR_INVALID_STATE: an upload runs, the file is open or the
 * sounds are unavailable.
 */
esp_err_t storage_sound_update(const char *id, const char *new_id, const char *title, const char *category);

esp_err_t storage_fs_info(size_t *total_bytes, size_t *used_bytes);

/* ---- Upload: stream into a temporary file, validate, then replace atomically ---- */

/** Checks a complete temporary file before commit. main wires the MP3 check of the audio component. */
typedef esp_err_t (*storage_validate_fn)(const char *path, void *ctx);
void storage_set_validator(storage_validate_fn fn, void *ctx);

typedef struct storage_upload storage_upload_t;

/**
 * Starts an upload. title NULL → id; category NULL → STORAGE_DEFAULT_CATEGORY.
 * ESP_ERR_INVALID_ARG: bad id, title or category.
 * ESP_ERR_NO_MEM: expected_bytes do not fit on the partition (HTTP 507).
 * ESP_ERR_INVALID_SIZE: library full (STORAGE_MAX_SOUNDS) and id is new.
 * ESP_ERR_INVALID_STATE: another upload is running or the sounds are unavailable.
 */
esp_err_t storage_upload_begin(const char *id, const char *title, const char *category,
                               size_t expected_bytes, storage_upload_t **out);

/** Appends data. ESP_ERR_NO_MEM when the partition is full. */
esp_err_t storage_upload_write(storage_upload_t *upload, const void *data, size_t len);

/**
 * Runs the validator, then replaces the previous version atomically. Frees upload in all cases.
 * Returns the validator's error (e.g. ESP_ERR_NOT_SUPPORTED → HTTP 415); the old version stays.
 */
esp_err_t storage_upload_commit(storage_upload_t *upload);

/** Discards the temporary file and frees upload. */
void storage_upload_abort(storage_upload_t *upload);

#ifdef __cplusplus
}
#endif
