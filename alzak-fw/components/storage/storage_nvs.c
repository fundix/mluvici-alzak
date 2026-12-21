/*
 * NVS namespace "alzak": settings, Wi-Fi credentials and generated secrets (plan §5, §6).
 * Secrets and passwords are never logged.
 */
#include <string.h>
#include "esp_log.h"
#include "esp_random.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "storage_priv.h"

#ifndef CONFIG_ALZAK_AUDIO_DEFAULT_VOLUME
/* The audio component's Kconfig is not part of this build: use the plan's default (§5). */
#define CONFIG_ALZAK_AUDIO_DEFAULT_VOLUME 25
#endif

static const char *TAG = "storage";

#define NVS_NAMESPACE     "alzak"
#define KEY_VOLUME        "volume"
#define KEY_MUTED         "muted"
#define KEY_BT_KEYBOARD   "bt_keyboard"
#define KEY_WIFI_SSID     "wifi_ssid"
#define KEY_WIFI_PASSWORD "wifi_password"

#define TOKEN_BYTES      16 /* 128 bits, 32 hex characters */
#define TOKEN_LEN        (2 * TOKEN_BYTES)
#define SOFTAP_PASS_LEN  12

/* No look-alikes: no 0/O/o, 1/l/I. 56 characters, about 70 bits for 12 characters. */
static const char SOFTAP_ALPHABET[] = "23456789abcdefghijkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ";
static const char HEX_DIGITS[] = "0123456789abcdef";

static const char *const SECRET_KEYS[] = {
    [STORAGE_SECRET_PLAYER_TOKEN] = "player_token",
    [STORAGE_SECRET_ADMIN_TOKEN] = "admin_token",
    [STORAGE_SECRET_SOFTAP_PASSWORD] = "softap_pass",
};

esp_err_t storage_nvs_open(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS needs erasing (%s): settings, Wi-Fi and tokens return to defaults",
                 esp_err_to_name(err));
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    if (err == ESP_OK) {
        err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &g_storage.nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS unavailable: %s", esp_err_to_name(err));
    }
    return err;
}

void storage_nvs_close(void)
{
    nvs_close(g_storage.nvs);
    g_storage.nvs = 0;
}

/* ---- Settings ---- */

static uint8_t get_u8(const char *key, uint8_t def)
{
    uint8_t value;
    esp_err_t err = nvs_get_u8(g_storage.nvs, key, &value);
    if (err == ESP_OK) {
        return value;
    }
    if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "setting %s unreadable (%s): using the default", key, esp_err_to_name(err));
    }
    return def;
}

static esp_err_t set_u8(const char *key, uint8_t value)
{
    esp_err_t err = nvs_set_u8(g_storage.nvs, key, value);
    if (err == ESP_OK) {
        g_storage.nvs_writes++;
    }
    return err;
}

static void settings_load_locked(storage_settings_t *out)
{
    uint8_t volume = get_u8(KEY_VOLUME, CONFIG_ALZAK_AUDIO_DEFAULT_VOLUME);
    out->volume_pct = volume <= 100 ? volume : CONFIG_ALZAK_AUDIO_DEFAULT_VOLUME;
    out->muted = get_u8(KEY_MUTED, 0) != 0;
    out->bt_keyboard_enabled = get_u8(KEY_BT_KEYBOARD, 0) != 0;
}

esp_err_t storage_settings_load(storage_settings_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    settings_load_locked(out);
    storage_unlock();
    return ESP_OK;
}

esp_err_t storage_settings_save(const storage_settings_t *settings)
{
    if (settings == NULL || settings->volume_pct > 100) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    /* Missing keys read as their defaults, so a value equal to the default is not written. */
    storage_settings_t stored;
    settings_load_locked(&stored);
    esp_err_t err = ESP_OK;
    bool dirty = false;
    if (settings->volume_pct != stored.volume_pct) {
        err = set_u8(KEY_VOLUME, settings->volume_pct);
        dirty = true;
    }
    if (err == ESP_OK && settings->muted != stored.muted) {
        err = set_u8(KEY_MUTED, settings->muted ? 1 : 0);
        dirty = true;
    }
    if (err == ESP_OK && settings->bt_keyboard_enabled != stored.bt_keyboard_enabled) {
        err = set_u8(KEY_BT_KEYBOARD, settings->bt_keyboard_enabled ? 1 : 0);
        dirty = true;
    }
    if (err == ESP_OK && dirty) {
        err = nvs_commit(g_storage.nvs);
    }
    storage_unlock();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "saving settings failed: %s", esp_err_to_name(err));
    }
    return err;
}

/* ---- Wi-Fi credentials ---- */

static bool is_hex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool wifi_valid(const storage_wifi_t *creds)
{
    size_t ssid_len = strnlen(creds->ssid, sizeof(creds->ssid));
    size_t pass_len = strnlen(creds->password, sizeof(creds->password));
    if (ssid_len == 0 || ssid_len > STORAGE_WIFI_SSID_MAX || pass_len > STORAGE_WIFI_PASSWORD_MAX) {
        return false; /* empty, or not terminated within the buffer */
    }
    if (pass_len > 0 && pass_len < 8) {
        return false; /* WPA2 passphrases have 8-63 characters */
    }
    for (size_t i = 0; i < pass_len; i++) {
        unsigned char c = (unsigned char)creds->password[i];
        if (c < 0x20 || c == 0x7f) {
            return false;
        }
        if (pass_len == 64 && !is_hex((char)c)) {
            return false; /* 64 characters is a raw PSK in hex */
        }
    }
    return true;
}

esp_err_t storage_wifi_get(storage_wifi_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    size_t len = sizeof(out->ssid);
    esp_err_t err = nvs_get_str(g_storage.nvs, KEY_WIFI_SSID, out->ssid, &len);
    if (err == ESP_OK) {
        len = sizeof(out->password);
        err = nvs_get_str(g_storage.nvs, KEY_WIFI_PASSWORD, out->password, &len);
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK; /* open network */
        }
    }
    storage_unlock();
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_ERR_NOT_FOUND;
    }
    if (err != ESP_OK) {
        memset(out, 0, sizeof(*out));
    }
    return err;
}

esp_err_t storage_wifi_set(const storage_wifi_t *creds)
{
    if (creds == NULL || !wifi_valid(creds)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_set_str(g_storage.nvs, KEY_WIFI_SSID, creds->ssid);
    if (err == ESP_OK) {
        g_storage.nvs_writes++;
        err = nvs_set_str(g_storage.nvs, KEY_WIFI_PASSWORD, creds->password);
    }
    if (err == ESP_OK) {
        g_storage.nvs_writes++;
        err = nvs_commit(g_storage.nvs);
    }
    storage_unlock();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "saving Wi-Fi credentials failed: %s", esp_err_to_name(err));
    }
    return err;
}

static esp_err_t erase_key(const char *key)
{
    esp_err_t err = nvs_erase_key(g_storage.nvs, key);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

esp_err_t storage_wifi_clear(void)
{
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = erase_key(KEY_WIFI_SSID);
    if (err == ESP_OK) {
        err = erase_key(KEY_WIFI_PASSWORD);
    }
    if (err == ESP_OK) {
        err = nvs_commit(g_storage.nvs);
    }
    storage_unlock();
    return err;
}

/* ---- Secrets ---- */

static size_t secret_len(storage_secret_t which)
{
    return which == STORAGE_SECRET_SOFTAP_PASSWORD ? SOFTAP_PASS_LEN : TOKEN_LEN;
}

static bool secret_char_ok(storage_secret_t which, char c)
{
    if (c == '\0') {
        return false;
    }
    const char *set = which == STORAGE_SECRET_SOFTAP_PASSWORD ? SOFTAP_ALPHABET : HEX_DIGITS;
    return strchr(set, c) != NULL;
}

/* out holds secret_len(which) + 1 bytes. */
static void secret_generate(storage_secret_t which, char *out)
{
    uint8_t rnd[TOKEN_BYTES];
    size_t n = 0;
    if (which == STORAGE_SECRET_SOFTAP_PASSWORD) {
        const unsigned alphabet = sizeof(SOFTAP_ALPHABET) - 1;
        const unsigned limit = 256 - 256 % alphabet; /* rejection sampling: no modulo bias */
        while (n < SOFTAP_PASS_LEN) {
            esp_fill_random(rnd, sizeof(rnd));
            for (size_t i = 0; i < sizeof(rnd) && n < SOFTAP_PASS_LEN; i++) {
                if (rnd[i] < limit) {
                    out[n++] = SOFTAP_ALPHABET[rnd[i] % alphabet];
                }
            }
        }
    } else {
        esp_fill_random(rnd, sizeof(rnd));
        for (size_t i = 0; i < TOKEN_BYTES; i++) {
            out[n++] = HEX_DIGITS[rnd[i] >> 4];
            out[n++] = HEX_DIGITS[rnd[i] & 0x0f];
        }
    }
    out[n] = '\0';
    memset(rnd, 0, sizeof(rnd));
}

static esp_err_t secret_store_new_locked(storage_secret_t which, char *value)
{
    secret_generate(which, value);
    esp_err_t err = nvs_set_str(g_storage.nvs, SECRET_KEYS[which], value);
    if (err == ESP_OK) {
        g_storage.nvs_writes++;
        err = nvs_commit(g_storage.nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "storing secret %s failed: %s", SECRET_KEYS[which], esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "created a new %s", SECRET_KEYS[which]);
    }
    return err;
}

esp_err_t storage_secret_get(storage_secret_t which, char *out, size_t out_len)
{
    if (out == NULL || (unsigned)which > STORAGE_SECRET_SOFTAP_PASSWORD) {
        return ESP_ERR_INVALID_ARG;
    }
    const size_t len = secret_len(which);
    if (out_len < len + 1) {
        if (out_len > 0) {
            out[0] = '\0';
        }
        return ESP_ERR_INVALID_SIZE;
    }
    if (!storage_enter()) {
        out[0] = '\0';
        return ESP_ERR_INVALID_STATE;
    }
    char value[STORAGE_SECRET_MAX + 1] = {0};
    size_t stored_len = sizeof(value);
    esp_err_t err = nvs_get_str(g_storage.nvs, SECRET_KEYS[which], value, &stored_len);
    bool valid = err == ESP_OK && strlen(value) == len;
    for (size_t i = 0; valid && i < len; i++) {
        valid = secret_char_ok(which, value[i]);
    }
    if (err == ESP_OK && !valid) {
        ESP_LOGW(TAG, "stored %s is malformed: replacing it", SECRET_KEYS[which]);
    } else if (err != ESP_OK && err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "%s unreadable (%s): replacing it", SECRET_KEYS[which], esp_err_to_name(err));
    }
    err = valid ? ESP_OK : secret_store_new_locked(which, value);
    storage_unlock();
    if (err == ESP_OK) {
        memcpy(out, value, len + 1);
    } else {
        out[0] = '\0';
    }
    memset(value, 0, sizeof(value));
    return err;
}

esp_err_t storage_secret_regenerate(storage_secret_t which)
{
    if ((unsigned)which > STORAGE_SECRET_SOFTAP_PASSWORD) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    char value[STORAGE_SECRET_MAX + 1];
    esp_err_t err = secret_store_new_locked(which, value);
    memset(value, 0, sizeof(value));
    storage_unlock();
    return err;
}
