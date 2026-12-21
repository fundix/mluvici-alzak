#pragma once
/*
 * Bluetooth HID host for a numeric keypad (plan M2a), BLE HID over GATT on the NimBLE host
 * (Classic Bluetooth keypads are not supported). Built only with CONFIG_ALZAK_BT_HID; without it
 * every call reports ESP_ERR_NOT_SUPPORTED and the state is BT_HID_STATE_UNAVAILABLE.
 *
 * First step of M2a: enough of the host to measure image size and RAM with Wi-Fi, MP3 and
 * the web running (start, scan, connect, count input reports). Key mapping, the web pages
 * and reconnecting to a bonded keypad come next.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "storage.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BT_HID_NAME_MAX 32
#define BT_HID_MAX_CANDIDATES 8
#define BT_HID_SCAN_MAX_S 60

typedef enum {
    BT_HID_STATE_UNAVAILABLE,  /* built without CONFIG_ALZAK_BT_HID */
    BT_HID_STATE_DISABLED,     /* stack not started */
    BT_HID_STATE_DISCONNECTED, /* stack running, no keypad */
    BT_HID_STATE_PAIRING,      /* scanning or connecting */
    BT_HID_STATE_CONNECTED,
} bt_hid_state_t;

typedef struct {
    uint8_t bda[6];        /* printed order, most significant byte first */
    bool ble;              /* always true since NimBLE (false was Classic HID) */
    uint8_t ble_addr_type; /* 0 public, 1 random, 2 and 3 resolvable */
    int8_t rssi;
    char name[BT_HID_NAME_MAX + 1];
} bt_hid_candidate_t;

/** Starts the controller (BLE) and the NimBLE host; the keypad host starts with the first scan. Idempotent. */
esp_err_t bt_hid_start(void);

/** Starts an active BLE scan in the background for `seconds` (2..60). */
esp_err_t bt_hid_scan(uint32_t seconds);

/** Copies the keyboards found by the last scan; returns how many. */
size_t bt_hid_candidates(bt_hid_candidate_t *out, size_t max);

/** Connects to a candidate of the last scan and pairs; blocks until connected or failed (up to 30 s). */
esp_err_t bt_hid_open(size_t index);

bt_hid_state_t bt_hid_get_state(void);

/** Lower-case name used in GET /status: unavailable, disabled, disconnected, pairing, connected. */
const char *bt_hid_state_name(bt_hid_state_t state);

/**
 * Pairing code to type on the keypad, while one is pending. Never logged; the caller shows it
 * only to an administrator (USB console now, admin web session later).
 */
bool bt_hid_pairing_code(uint32_t *code);

/** Number of HID input reports received since start (no key history is kept). */
uint32_t bt_hid_reports(void);

/**
 * Gives the Bluetooth memory (controller and host) back to the heap, when Bluetooth stays
 * off until the next restart. Afterwards bt_hid_start() fails with ESP_ERR_INVALID_STATE.
 */
esp_err_t bt_hid_release_memory(void);

/* ---- Bluetooth button: Shelly BLU Button1 or another BTHome v2 button (BLE, plan M2a) ---- */

/** Runs in the button task (never in the Bluetooth callback): do the action of one press. */
typedef void (*bt_button_handler_t)(storage_btn_event_t event, void *ctx);

typedef struct {
    bool listening;
    bool learning;
    bool bound;
    bool has_key;
    uint8_t mac[6];
    uint32_t presses;  /* accepted presses since start */
    uint32_t rejected; /* packets of the bound button that failed decryption or repeated a counter */
    bool seen;         /* a packet of the bound button arrived since start */
    uint32_t last_seen_s;
    int8_t rssi;
    bool encrypted;
    bool has_battery;
    uint8_t battery_pct;
    uint32_t task_stack_free; /* lowest free stack of the button task so far, bytes */
} bt_button_info_t;

/** Starts Bluetooth if needed and listens for the bound button (passive BLE scan). */
esp_err_t bt_hid_button_start(bt_button_handler_t handler, void *ctx);

/** For `seconds` (5-120), binds the first BTHome button that sends a press, and saves it. */
esp_err_t bt_hid_button_learn(uint32_t seconds);

/** Removes the bound button and its key. */
esp_err_t bt_hid_button_forget(void);

/** Sets the BTHome key (16 bytes) of the bound button, or removes it with NULL. Never logged. */
esp_err_t bt_hid_button_set_key(const uint8_t *key);

void bt_hid_button_info(bt_button_info_t *out);

/** Test aid: runs the action of a press as if the button had sent it (while listening). */
esp_err_t bt_hid_button_simulate(storage_btn_event_t event);

#ifdef __cplusplus
}
#endif
