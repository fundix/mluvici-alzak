/*
 * Actions of the Bluetooth button (plan M2a). Each kind of press plays a sound by id, a random
 * sound (from a category), or nothing. The player applies the same rules as for the web and the
 * API: mute, queue, duplicate and cooldown.
 */
#include "ble_actions.h"

#include <stdio.h>
#include <string.h>
#include "admin_cmds.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "player.h"

static const char *TAG = "ble_actions";

/* Chosen by the owner on 2026-12-19 for the takes in the device library. */
static const storage_btn_binding_t DEFAULTS[STORAGE_BTN_EVENTS] = {
    [STORAGE_BTN_PRESS] = {.action = STORAGE_BTN_ACTION_RANDOM, .arg = ""},
    [STORAGE_BTN_DOUBLE] = {.action = STORAGE_BTN_ACTION_PLAY, .arg = "take_094108"}, /* "šmídovina" */
    [STORAGE_BTN_TRIPLE] = {.action = STORAGE_BTN_ACTION_PLAY, .arg = "take_092502"}, /* "tiket" */
    [STORAGE_BTN_LONG] = {.action = STORAGE_BTN_ACTION_PLAY, .arg = "take_092534"},   /* "založ tiket" */
};

static const char *const EVENT_NAMES[STORAGE_BTN_EVENTS] = {"press", "double", "triple", "long"};

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static storage_btn_binding_t s_map[STORAGE_BTN_EVENTS];
static bool s_loaded;

void ble_actions_load(void)
{
    storage_btn_binding_t map[STORAGE_BTN_EVENTS];
    if (storage_btn_map_get(map) != ESP_OK) {
        memcpy(map, DEFAULTS, sizeof(map));
    }
    taskENTER_CRITICAL(&s_mux);
    memcpy(s_map, map, sizeof(s_map));
    s_loaded = true;
    taskEXIT_CRITICAL(&s_mux);
}

void ble_actions_get(storage_btn_binding_t out[STORAGE_BTN_EVENTS])
{
    taskENTER_CRITICAL(&s_mux);
    const bool loaded = s_loaded;
    taskEXIT_CRITICAL(&s_mux);
    if (!loaded) {
        ble_actions_load();
    }
    taskENTER_CRITICAL(&s_mux);
    memcpy(out, s_map, sizeof(s_map));
    taskEXIT_CRITICAL(&s_mux);
}

esp_err_t ble_actions_set_all(const storage_btn_binding_t map[STORAGE_BTN_EVENTS])
{
    if (map == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    const esp_err_t err = storage_btn_map_set(map); /* validates every binding first */
    if (err == ESP_OK) {
        taskENTER_CRITICAL(&s_mux);
        memcpy(s_map, map, sizeof(s_map));
        s_loaded = true;
        taskEXIT_CRITICAL(&s_mux);
    }
    return err;
}

esp_err_t ble_actions_set(storage_btn_event_t event, const storage_btn_binding_t *binding)
{
    if ((unsigned)event >= STORAGE_BTN_EVENTS || binding == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    storage_btn_binding_t map[STORAGE_BTN_EVENTS];
    ble_actions_get(map);
    map[event] = *binding;
    return ble_actions_set_all(map);
}

void ble_actions_sound_renamed(const char *old_id, const char *new_id)
{
    if (old_id == NULL || new_id == NULL || strcmp(old_id, new_id) == 0) {
        return;
    }
    storage_btn_binding_t map[STORAGE_BTN_EVENTS];
    ble_actions_get(map); /* also the defaults when nothing is saved: they name sounds by id too */
    bool changed = false;
    for (int i = 0; i < STORAGE_BTN_EVENTS; i++) {
        if (map[i].action == STORAGE_BTN_ACTION_PLAY && strcmp(map[i].arg, old_id) == 0) {
            strlcpy(map[i].arg, new_id, sizeof(map[i].arg));
            changed = true;
        }
    }
    if (!changed) {
        return;
    }
    const esp_err_t err = ble_actions_set_all(map);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "button actions now play %s instead of %s", new_id, old_id);
    } else {
        ESP_LOGW(TAG, "button actions still name %s: %s", old_id, esp_err_to_name(err));
    }
}

void ble_actions_run(storage_btn_event_t event, void *ctx)
{
    (void)ctx;
    if ((unsigned)event >= STORAGE_BTN_EVENTS) {
        return;
    }
    storage_btn_binding_t map[STORAGE_BTN_EVENTS];
    ble_actions_get(map);
    const storage_btn_binding_t *b = &map[event];
    player_result_t r;
    if (b->action == STORAGE_BTN_ACTION_PLAY) {
        r = player_play_id(b->arg, PLAYER_PRIORITY_NORMAL);
    } else if (b->action == STORAGE_BTN_ACTION_RANDOM) {
        r = player_play_category(b->arg[0] != '\0' ? b->arg : NULL, PLAYER_PRIORITY_NORMAL);
    } else {
        return;
    }
    ESP_LOGI(TAG, "bluetooth button %s: %s %s", EVENT_NAMES[event], admin_player_status_name(r.status), r.id);
}

const char *ble_actions_event_name(storage_btn_event_t event)
{
    return (unsigned)event < STORAGE_BTN_EVENTS ? EVENT_NAMES[event] : "?";
}

bool ble_actions_parse_event(const char *name, storage_btn_event_t *out)
{
    for (int i = 0; i < STORAGE_BTN_EVENTS; i++) {
        if (strcmp(name, EVENT_NAMES[i]) == 0) {
            *out = (storage_btn_event_t)i;
            return true;
        }
    }
    return false;
}

void ble_actions_describe(const storage_btn_binding_t *b, char *buf, size_t len)
{
    switch (b->action) {
    case STORAGE_BTN_ACTION_PLAY:
        snprintf(buf, len, "play %s", b->arg);
        break;
    case STORAGE_BTN_ACTION_RANDOM:
        if (b->arg[0] != '\0') {
            snprintf(buf, len, "random sound from %s", b->arg);
        } else {
            snprintf(buf, len, "random sound");
        }
        break;
    default:
        snprintf(buf, len, "nothing");
        break;
    }
}
