#pragma once
/* What the Bluetooth button does (plan M2a): defaults, the saved mapping, running a press. */
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "storage.h"

/** Loads the saved mapping, or the defaults when none is saved. */
void ble_actions_load(void);

void ble_actions_get(storage_btn_binding_t out[STORAGE_BTN_EVENTS]);

/** Validates and saves the action of one kind of press; the others stay. */
esp_err_t ble_actions_set(storage_btn_event_t event, const storage_btn_binding_t *binding);

/** Validates and saves all four actions at once (web, PATCH /button/bindings). */
esp_err_t ble_actions_set_all(const storage_btn_binding_t map[STORAGE_BTN_EVENTS]);

/** A sound got a new id: the presses that played it now play it under that id. */
void ble_actions_sound_renamed(const char *old_id, const char *new_id);

/** Button handler (bt_hid button task): queues the sound through the player. */
void ble_actions_run(storage_btn_event_t event, void *ctx);

/** "press", "double", "triple", "long". */
const char *ble_actions_event_name(storage_btn_event_t event);
bool ble_actions_parse_event(const char *name, storage_btn_event_t *out);

/** Human-readable action, e.g. "play take_094108" or "random sound". */
void ble_actions_describe(const storage_btn_binding_t *binding, char *buf, size_t len);
