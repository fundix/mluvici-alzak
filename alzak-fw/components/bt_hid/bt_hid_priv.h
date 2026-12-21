#pragma once
/* Internal to the bt_hid component: state shared between bt_hid.c, bt_hid_gap.c and the rest. */
#include "sdkconfig.h"

#if CONFIG_ALZAK_BT_HID

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "bt_hid.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

struct ble_gap_event;

/* Bits in bt_hid_events */
#define BT_HID_EV_SYNCED BIT0    /* NimBLE host in sync with the controller */
#define BT_HID_EV_SCAN_DONE BIT1 /* a timed keypad scan ended */

#define BT_HID_PAIRING_CODE_MOD 1000000u /* six digits, like a BLE passkey */

extern EventGroupHandle_t bt_hid_events;

/**
 * NimBLE keeps addresses least significant byte first. This component, the console and the
 * saved button use the printed order (most significant byte first) and the BTHome nonce needs
 * it too. Reverses the bytes; works in both directions.
 */
void bt_hid_addr_flip(const uint8_t in[6], uint8_t out[6]);

/** Adds or updates a keyboard found by a scan (NimBLE host task); bda in printed order. */
void bt_hid_add_candidate(const uint8_t bda[6], bool ble, uint8_t addr_type, int8_t rssi, const uint8_t *name,
                          size_t name_len);

/** Sets the name of a candidate already in the list (from its scan response). */
void bt_hid_name_candidate(const uint8_t bda[6], const uint8_t *name, size_t name_len);

/** Pairing code to show to the administrator; cleared when pairing ends. Never logged. */
void bt_hid_set_code(uint32_t code);
void bt_hid_clear_code(void);

/** Pairing parameters and the GAP listener for pairing events; call before the host starts. */
esp_err_t bt_hid_gap_init(void);

/** Sets the pairing parameters again: esp_hidh_init() overwrites them with its own. */
void bt_hid_gap_security(void);

/** Discovery callback of both scans (NimBLE host task): button listener and keypad list. */
int bt_hid_gap_disc_cb(struct ble_gap_event *event, void *arg);

/* bt_hid.c: the stack and the scanner shared by the keypad scan and the button listener */
bool bt_hid_started(void);

/** Own address type for scanning and connecting, chosen when the host synced. */
uint8_t bt_hid_own_addr_type(void);

/** Turns the passive listening scan for the button on or off. */
esp_err_t bt_hid_listen(bool on);

/**
 * Stops the listening scan if it runs, and starts it again afterwards: around a keypad scan,
 * and around connecting to the keypad (NimBLE does not connect while it scans).
 */
void bt_hid_listen_pause(void);
void bt_hid_listen_resume(void);

/* bt_hid_keypad.c */

/** True while a keypad scan runs: scan results then also go to the candidate list. */
bool bt_hid_keypad_scanning(void);

/** Keypad connected, or a scan or connection under way (GET /status "bluetooth"). */
void bt_hid_keypad_status(bool *connected, bool *busy);

/** Every BLE advertisement received while scanning (NimBLE host task): the button listener. */
void bt_hid_button_on_adv(const uint8_t bda[6], int rssi, const uint8_t *adv, size_t adv_len);

#endif /* CONFIG_ALZAK_BT_HID */
