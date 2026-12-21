/*
 * NVS records of the Bluetooth button (plan M2a): the bound Shelly BLU Button1 with its optional
 * BTHome key, and what each kind of press does. Fixed byte layouts with a version byte, so a
 * firmware change of the C structures cannot misread them. The key is never logged.
 */
#include <string.h>
#include "esp_log.h"
#include "storage_priv.h"

static const char *TAG = "storage";

#define KEY_BLE_BUTTON "ble_btn"
#define KEY_BTN_MAP    "btn_map"
#define FORMAT_VERSION 1

#define BUTTON_REC_LEN (1 + 6 + 1 + STORAGE_BTN_KEY_LEN)
#define MAP_ARG_LEN    (STORAGE_ID_MAX + 1)
#define MAP_REC_LEN    (1 + STORAGE_BTN_EVENTS * (1 + MAP_ARG_LEN))

static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = p;
    while (n--) {
        *v++ = 0;
    }
}

static esp_err_t get_blob(const char *key, uint8_t *buf, size_t len)
{
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    size_t stored = len;
    esp_err_t err = nvs_get_blob(g_storage.nvs, key, buf, &stored);
    storage_unlock();
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_ERR_NOT_FOUND;
    }
    if (err == ESP_ERR_NVS_INVALID_LENGTH || (err == ESP_OK && (stored != len || buf[0] != FORMAT_VERSION))) {
        ESP_LOGW(TAG, "%s has an unknown format: ignoring it", key);
        return ESP_ERR_NOT_FOUND;
    }
    return err;
}

static esp_err_t set_blob(const char *key, const uint8_t *buf, size_t len)
{
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_set_blob(g_storage.nvs, key, buf, len);
    if (err == ESP_OK) {
        g_storage.nvs_writes++;
        err = nvs_commit(g_storage.nvs);
    }
    storage_unlock();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "saving %s failed: %s", key, esp_err_to_name(err));
    }
    return err;
}

/* ---- Bound button ---- */

esp_err_t storage_ble_button_get(storage_ble_button_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    uint8_t rec[BUTTON_REC_LEN];
    esp_err_t err = get_blob(KEY_BLE_BUTTON, rec, sizeof(rec));
    if (err == ESP_OK) {
        memcpy(out->mac, &rec[1], 6);
        out->has_key = rec[7] != 0;
        if (out->has_key) {
            memcpy(out->key, &rec[8], STORAGE_BTN_KEY_LEN);
        }
    }
    wipe(rec, sizeof(rec));
    return err;
}

esp_err_t storage_ble_button_set(const storage_ble_button_t *button)
{
    if (button == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t rec[BUTTON_REC_LEN] = {FORMAT_VERSION};
    memcpy(&rec[1], button->mac, 6);
    rec[7] = button->has_key ? 1 : 0;
    if (button->has_key) {
        memcpy(&rec[8], button->key, STORAGE_BTN_KEY_LEN);
    }
    esp_err_t err = set_blob(KEY_BLE_BUTTON, rec, sizeof(rec));
    wipe(rec, sizeof(rec));
    return err;
}

esp_err_t storage_ble_button_clear(void)
{
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_erase_key(g_storage.nvs, KEY_BLE_BUTTON);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    } else if (err == ESP_OK) {
        err = nvs_commit(g_storage.nvs);
    }
    storage_unlock();
    return err;
}

/* ---- Actions of the presses ---- */

static bool binding_valid(const storage_btn_binding_t *b)
{
    if (strnlen(b->arg, sizeof(b->arg)) >= sizeof(b->arg)) {
        return false; /* not terminated */
    }
    switch (b->action) {
    case STORAGE_BTN_ACTION_NONE:
        return true;
    case STORAGE_BTN_ACTION_PLAY:
        return storage_id_valid(b->arg);
    case STORAGE_BTN_ACTION_RANDOM:
        return b->arg[0] == '\0' || storage_category_valid(b->arg);
    default:
        return false;
    }
}

esp_err_t storage_btn_map_get(storage_btn_binding_t map[STORAGE_BTN_EVENTS])
{
    if (map == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(map, 0, sizeof(storage_btn_binding_t) * STORAGE_BTN_EVENTS);
    uint8_t rec[MAP_REC_LEN];
    esp_err_t err = get_blob(KEY_BTN_MAP, rec, sizeof(rec));
    if (err != ESP_OK) {
        return err;
    }
    for (size_t i = 0; i < STORAGE_BTN_EVENTS; i++) {
        const uint8_t *p = &rec[1 + i * (1 + MAP_ARG_LEN)];
        map[i].action = p[0];
        memcpy(map[i].arg, &p[1], MAP_ARG_LEN);
        if (!binding_valid(&map[i])) {
            ESP_LOGW(TAG, "%s is damaged: using the defaults", KEY_BTN_MAP);
            memset(map, 0, sizeof(storage_btn_binding_t) * STORAGE_BTN_EVENTS);
            return ESP_ERR_NOT_FOUND;
        }
    }
    return ESP_OK;
}

esp_err_t storage_btn_map_set(const storage_btn_binding_t map[STORAGE_BTN_EVENTS])
{
    if (map == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t rec[MAP_REC_LEN] = {FORMAT_VERSION};
    for (size_t i = 0; i < STORAGE_BTN_EVENTS; i++) {
        if (!binding_valid(&map[i])) {
            return ESP_ERR_INVALID_ARG;
        }
        uint8_t *p = &rec[1 + i * (1 + MAP_ARG_LEN)];
        p[0] = map[i].action;
        memcpy(&p[1], map[i].arg, MAP_ARG_LEN);
    }
    return set_blob(KEY_BTN_MAP, rec, sizeof(rec));
}
