/*
 * Bluetooth controls (plan M2a), core: starting the controller and the NimBLE host, giving the
 * memory back when Bluetooth stays off, the passive scan that listens for the button, and the
 * overall state. The keypad host is in bt_hid_keypad.c, scan results and pairing in bt_hid_gap.c,
 * the button listener in bt_hid_button.c. Follows the ESP-IDF v6.1.1 example
 * examples/bluetooth/esp_hid_host (Unlicense OR CC0-1.0) in its NimBLE variant.
 *
 * NimBLE callbacks only update state. Pairing codes and key reports are never logged.
 */
#include "bt_hid.h"

#include <string.h>
#include "sdkconfig.h"

const char *bt_hid_state_name(bt_hid_state_t state)
{
    switch (state) {
    case BT_HID_STATE_DISABLED:
        return "disabled";
    case BT_HID_STATE_DISCONNECTED:
        return "disconnected";
    case BT_HID_STATE_PAIRING:
        return "pairing";
    case BT_HID_STATE_CONNECTED:
        return "connected";
    case BT_HID_STATE_UNAVAILABLE:
    default:
        return "unavailable";
    }
}

#if !CONFIG_ALZAK_BT_HID

esp_err_t bt_hid_start(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t bt_hid_scan(uint32_t seconds) { (void)seconds; return ESP_ERR_NOT_SUPPORTED; }
size_t bt_hid_candidates(bt_hid_candidate_t *out, size_t max) { (void)out; (void)max; return 0; }
esp_err_t bt_hid_open(size_t index) { (void)index; return ESP_ERR_NOT_SUPPORTED; }
bt_hid_state_t bt_hid_get_state(void) { return BT_HID_STATE_UNAVAILABLE; }
bool bt_hid_pairing_code(uint32_t *code) { (void)code; return false; }
uint32_t bt_hid_reports(void) { return 0; }
esp_err_t bt_hid_release_memory(void) { return ESP_ERR_NOT_SUPPORTED; }

#else /* CONFIG_ALZAK_BT_HID */

#include "bt_hid_priv.h"
#include "esp_bt.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "host/ble_hs.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

/* NimBLE bond storage in NVS; the store has no public header (as in the ESP-IDF examples). */
void ble_store_config_init(void);

static const char *TAG = "bt_hid";

/* Button listening: passive scan 30 ms of every 50 ms, the rest of the air time stays with Wi-Fi. */
#define LISTEN_INTERVAL 0x50 /* 0.625 ms units: 50 ms */
#define LISTEN_WINDOW 0x30   /* 30 ms */
#define SYNC_WAIT_MS 3000

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
#define LOCK() taskENTER_CRITICAL(&s_mux)
#define UNLOCK() taskEXIT_CRITICAL(&s_mux)

static struct {
    bool started;
    bool released;         /* memory given back: no Bluetooth until restart */
    bool listen;           /* the button listener wants the passive scan */
    uint8_t own_addr_type; /* set when the host syncs, before started */
} s;

EventGroupHandle_t bt_hid_events;

static int free_heap(void)
{
    return (int)heap_caps_get_free_size(MALLOC_CAP_8BIT);
}

bool bt_hid_started(void)
{
    LOCK();
    const bool started = s.started;
    UNLOCK();
    return started;
}

uint8_t bt_hid_own_addr_type(void)
{
    return s.own_addr_type;
}

void bt_hid_addr_flip(const uint8_t in[6], uint8_t out[6])
{
    uint8_t tmp[6];
    for (int i = 0; i < 6; i++) {
        tmp[i] = in[5 - i];
    }
    memcpy(out, tmp, sizeof(tmp));
}

/* ---- NimBLE host ---- */

static void on_sync(void)
{
    uint8_t type = BLE_OWN_ADDR_PUBLIC;
    if (ble_hs_id_infer_auto(0, &type) != 0) {
        type = BLE_OWN_ADDR_PUBLIC;
    }
    s.own_addr_type = type;
    xEventGroupSetBits(bt_hid_events, BT_HID_EV_SYNCED);
}

static void on_reset(int reason)
{
    xEventGroupClearBits(bt_hid_events, BT_HID_EV_SYNCED);
    ESP_LOGW(TAG, "host reset: reason %d", reason);
}

static void host_task(void *arg)
{
    (void)arg;
    nimble_port_run(); /* returns only after nimble_port_stop() */
    nimble_port_freertos_deinit();
}

/* ---- Scanner: passive listening for the button, paused by keypad scans and connects ---- */

static esp_err_t listen_start(void)
{
    const struct ble_gap_disc_params params = {
        .itvl = LISTEN_INTERVAL,
        .window = LISTEN_WINDOW,
        .filter_policy = BLE_HCI_SCAN_FILT_NO_WL,
        .passive = 1,
        /* The controller drops identical packets (address + data, sdkconfig.bt_hid): the
           repeats of one press; a new press has a new packet id and gets through. */
        .filter_duplicates = 1,
    };
    const int rc = ble_gap_disc(s.own_addr_type, BLE_HS_FOREVER, &params, bt_hid_gap_disc_cb, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGE(TAG, "listening did not start: %d", rc);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static void listen_stop(void)
{
    (void)ble_gap_disc_cancel(); /* synchronous; BLE_HS_EALREADY when no scan runs */
}

esp_err_t bt_hid_listen(bool on)
{
    LOCK();
    const bool started = s.started;
    if (started) {
        s.listen = on;
    }
    UNLOCK();
    if (!started) {
        return ESP_ERR_INVALID_STATE;
    }
    if (bt_hid_keypad_scanning()) {
        return ESP_OK; /* the keypad scan resumes listening when it ends */
    }
    if (on) {
        return listen_start();
    }
    listen_stop();
    return ESP_OK;
}

void bt_hid_listen_pause(void)
{
    LOCK();
    const bool listening = s.listen;
    UNLOCK();
    if (listening) {
        listen_stop();
    }
}

void bt_hid_listen_resume(void)
{
    LOCK();
    const bool listening = s.listen;
    UNLOCK();
    if (listening && listen_start() != ESP_OK) {
        ESP_LOGE(TAG, "button listening did not resume");
    }
}

/* ---- Public API ---- */

esp_err_t bt_hid_start(void)
{
    if (s.started) {
        return ESP_OK;
    }
    if (s.released) {
        return ESP_ERR_INVALID_STATE; /* Bluetooth is off until the next restart */
    }
    if (bt_hid_events == NULL) {
        bt_hid_events = xEventGroupCreate();
        ESP_RETURN_ON_FALSE(bt_hid_events != NULL, ESP_ERR_NO_MEM, TAG, "event group");
    }

    /* A failure below leaves the stack half started: restart the device before trying again. */
    const int heap0 = free_heap();
    /* BLE only: releases the Classic part of the controller memory, starts the controller in
       BLE mode (sdkconfig.bt_hid) and initialises the host. */
    ESP_RETURN_ON_ERROR(nimble_port_init(), TAG, "NimBLE init");
    const int heap1 = free_heap();
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    ESP_RETURN_ON_ERROR(bt_hid_gap_init(), TAG, "GAP");
    ble_store_config_init();
    xEventGroupClearBits(bt_hid_events, BT_HID_EV_SYNCED);
    nimble_port_freertos_init(host_task);
    if ((xEventGroupWaitBits(bt_hid_events, BT_HID_EV_SYNCED, pdFALSE, pdTRUE, pdMS_TO_TICKS(SYNC_WAIT_MS)) &
         BT_HID_EV_SYNCED) == 0) {
        ESP_LOGE(TAG, "host did not sync with the controller");
        return ESP_ERR_TIMEOUT;
    }
    const int heap2 = free_heap();

    LOCK();
    s.started = true;
    UNLOCK();
    ESP_LOGI(TAG, "started (NimBLE, BLE): heap %d B, used by controller + host %d B, host task %d B", heap2,
             heap0 - heap1, heap1 - heap2);
    return ESP_OK;
}

bt_hid_state_t bt_hid_get_state(void)
{
    if (!bt_hid_started()) {
        return BT_HID_STATE_DISABLED;
    }
    bool connected = false;
    bool busy = false;
    bt_hid_keypad_status(&connected, &busy);
    return connected ? BT_HID_STATE_CONNECTED : busy ? BT_HID_STATE_PAIRING : BT_HID_STATE_DISCONNECTED;
}

esp_err_t bt_hid_release_memory(void)
{
    if (s.started) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s.released) {
        return ESP_OK;
    }
    const esp_err_t err = esp_bt_mem_release(ESP_BT_MODE_BTDM);
    if (err == ESP_OK) {
        s.released = true;
    }
    return err;
}

#endif /* CONFIG_ALZAK_BT_HID */
