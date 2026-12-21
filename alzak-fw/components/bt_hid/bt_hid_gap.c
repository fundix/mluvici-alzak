/*
 * GAP side of the Bluetooth controls (plan M2a), NimBLE: scan results for the button listener
 * and the keypad list, and pairing (Alzák shows a code, the keypad types it). Follows the ESP-IDF
 * v6.1.1 example examples/bluetooth/esp_hid_host (Unlicense OR CC0-1.0). The callbacks run in
 * the NimBLE host task; pairing codes go only to bt_hid_set_code(), never to the log.
 */
#include "bt_hid_priv.h"

#if CONFIG_ALZAK_BT_HID

#include <string.h>
#include "esp_log.h"
#include "esp_random.h"
#include "host/ble_hs.h"

static const char *TAG = "bt_hid";

/* Advertising data types (Bluetooth Assigned Numbers) */
#define AD_UUID16_PART 0x02
#define AD_UUID16_CMPL 0x03
#define AD_NAME_SHORT 0x08
#define AD_NAME_CMPL 0x09
#define AD_APPEARANCE 0x19

#define UUID16_HID_SERVICE 0x1812u
#define BLE_APPEARANCE_HID_MASK 0xffc0u
#define BLE_APPEARANCE_HID 0x03c0u /* HID category: keyboard, mouse, gamepad, ... */

static struct ble_gap_event_listener s_listener;

/* ---- Scan results ---- */

/** Data of the first AD structure of `type`, or NULL. Stops at malformed or zero-length data. */
static const uint8_t *ad_find(const uint8_t *d, size_t len, uint8_t type, uint8_t *out_len)
{
    size_t i = 0;
    while (i < len) {
        const uint8_t l = d[i]; /* covers the type byte and the data */
        if (l == 0 || i + 1u + l > len) {
            return NULL;
        }
        if (d[i + 1] == type) {
            *out_len = (uint8_t)(l - 1u);
            return &d[i + 2];
        }
        i += 1u + l;
    }
    return NULL;
}

static bool ad_is_hid(const uint8_t *adv, size_t adv_len)
{
    uint8_t len = 0;
    const uint8_t *d = ad_find(adv, adv_len, AD_UUID16_CMPL, &len);
    if (d == NULL) {
        d = ad_find(adv, adv_len, AD_UUID16_PART, &len);
    }
    for (uint8_t i = 0; d != NULL && i + 1 < len; i += 2) {
        if ((uint16_t)(d[i] | (d[i + 1] << 8)) == UUID16_HID_SERVICE) {
            return true;
        }
    }
    d = ad_find(adv, adv_len, AD_APPEARANCE, &len);
    if (d != NULL && len >= 2) {
        const uint16_t appearance = (uint16_t)(d[0] | (d[1] << 8));
        return (appearance & BLE_APPEARANCE_HID_MASK) == BLE_APPEARANCE_HID;
    }
    return false;
}

static void keypad_result(const struct ble_gap_disc_desc *r, const uint8_t bda[6])
{
    uint8_t name_len = 0;
    const uint8_t *name = ad_find(r->data, r->length_data, AD_NAME_CMPL, &name_len);
    if (name == NULL) {
        name = ad_find(r->data, r->length_data, AD_NAME_SHORT, &name_len);
    }
    if (ad_is_hid(r->data, r->length_data)) {
        bt_hid_add_candidate(bda, true, r->addr.type, r->rssi, name, name ? name_len : 0);
    } else if (name != NULL && r->event_type == BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP) {
        /* NimBLE reports the scan response apart from the advertisement; the name often
           comes only in the response. */
        bt_hid_name_candidate(bda, name, name_len);
    }
}

int bt_hid_gap_disc_cb(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_DISC: {
        const struct ble_gap_disc_desc *r = &event->disc;
        uint8_t bda[6];
        bt_hid_addr_flip(r->addr.val, bda);
        if (bt_hid_keypad_scanning()) {
            keypad_result(r, bda);
        }
        bt_hid_button_on_adv(bda, r->rssi, r->data, r->length_data);
        break;
    }
    case BLE_GAP_EVENT_DISC_COMPLETE:
        xEventGroupSetBits(bt_hid_events, BT_HID_EV_SCAN_DONE);
        break;
    default:
        break;
    }
    return 0;
}

/* ---- Pairing ---- */

/*
 * Every GAP event of a connection, next to the HID host's own callback (esp_hidh, which handles
 * the connection itself). The HID host leaves the passkey of a display-only device unanswered,
 * so the code is chosen and injected here.
 */
static int gap_listener(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_PASSKEY_ACTION:
        if (event->passkey.params.action == BLE_SM_IOACT_DISP) {
            /* Passkey entry: the administrator types the code on the keypad, then Enter. */
            struct ble_sm_io io = {
                .action = BLE_SM_IOACT_DISP,
                .passkey = esp_random() % BT_HID_PAIRING_CODE_MOD,
            };
            if (ble_sm_inject_io(event->passkey.conn_handle, &io) == 0) {
                bt_hid_set_code(io.passkey);
            } else {
                ESP_LOGW(TAG, "pairing code not accepted by the host");
            }
        }
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
        bt_hid_clear_code();
        if (event->enc_change.status == 0) {
            ESP_LOGI(TAG, "keypad link encrypted");
        } else {
            ESP_LOGW(TAG, "BLE pairing failed: status %d", event->enc_change.status);
        }
        break;
    default:
        break;
    }
    return 0;
}

void bt_hid_gap_security(void)
{
    /* Alzák shows the code and the keypad types it: Secure Connections, MITM protection, bonding. */
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_DISPLAY_ONLY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
}

esp_err_t bt_hid_gap_init(void)
{
    bt_hid_gap_security();
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr; /* full bond store: drop the oldest */
    const int rc = ble_gap_event_listener_register(&s_listener, gap_listener, NULL);
    return rc == 0 || rc == BLE_HS_EALREADY ? ESP_OK : ESP_FAIL;
}

#endif /* CONFIG_ALZAK_BT_HID */
