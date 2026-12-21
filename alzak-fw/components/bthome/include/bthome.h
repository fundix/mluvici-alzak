#pragma once
/*
 * BTHome v2 advertisement parser (https://bthome.io/format/), used for the Shelly BLU Button1
 * (plan M2a). Pure C, no Bluetooth: the caller hands in the raw advertising data it received.
 * Encrypted packets (AES-CCM, https://bthome.io/encryption/) are decrypted with a 16-byte key.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BTHOME_UUID 0xFCD2
#define BTHOME_KEY_LEN 16
#define BTHOME_MAX_BUTTONS 4

/* Button event values of object 0x3A */
typedef enum {
    BTHOME_BUTTON_NONE = 0x00,
    BTHOME_BUTTON_PRESS = 0x01,
    BTHOME_BUTTON_DOUBLE_PRESS = 0x02,
    BTHOME_BUTTON_TRIPLE_PRESS = 0x03,
    BTHOME_BUTTON_LONG_PRESS = 0x04,
    BTHOME_BUTTON_LONG_DOUBLE_PRESS = 0x05,
    BTHOME_BUTTON_LONG_TRIPLE_PRESS = 0x06,
    BTHOME_BUTTON_HOLD_PRESS = 0x80,
    BTHOME_BUTTON_HOLD_RELEASE = 0x81,
    BTHOME_BUTTON_HOLD_LEGACY = 0xFE, /* Shelly BLU Button1 firmware before 1.0.20 */
} bthome_button_event_t;

typedef struct {
    bool encrypted;
    bool trigger_based;   /* sends only on events, not at a regular interval */
    uint32_t counter;     /* encrypted packets: must increase from packet to packet */
    bool has_packet_id;
    uint8_t packet_id;    /* object 0x00: changes when the data changes */
    bool has_battery;
    uint8_t battery_pct;  /* object 0x01 */
    uint8_t n_buttons;
    uint8_t button[BTHOME_MAX_BUTTONS]; /* object 0x3A events in order, bthome_button_event_t */
} bthome_packet_t;

/**
 * Finds BTHome service data (AD type 0x16 with UUID 0xFCD2) in raw advertising data
 * (advertisement followed by the scan response). Returns the bytes after the UUID, starting with
 * the device information byte, and their length; NULL when there is none or the data is malformed.
 */
const uint8_t *bthome_find(const uint8_t *adv, size_t adv_len, size_t *len);

/**
 * Parses BTHome v2 service data as returned by bthome_find().
 * mac: advertiser address in display order (as printed, most significant byte first), used in
 * the nonce of encrypted packets. key: BTHOME_KEY_LEN bytes, or NULL for unencrypted devices.
 * Errors: ESP_ERR_INVALID_SIZE (truncated), ESP_ERR_NOT_SUPPORTED (not version 2, or an object
 * id this parser does not know), ESP_ERR_INVALID_STATE (encrypted but no key),
 * ESP_ERR_INVALID_CRC (wrong key or tampered packet). out is cleared first.
 */
esp_err_t bthome_parse(const uint8_t *data, size_t len, const uint8_t mac[6], const uint8_t *key,
                       bthome_packet_t *out);

#ifdef __cplusplus
}
#endif
