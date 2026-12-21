/*
 * Keypad side of the Bluetooth controls (plan M2a): HID host (esp_hidh over NimBLE), keypad scan,
 * candidates, connecting and the pairing code. The host starts with the first keypad scan, so a
 * firmware that only listens for the button does not hold its event task.
 * Follows the ESP-IDF v6.1.1 example examples/bluetooth/esp_hid_host (Unlicense OR CC0-1.0).
 */
#include "bt_hid.h"

#include <string.h>
#include "sdkconfig.h"

#if CONFIG_ALZAK_BT_HID

#include "bt_hid_priv.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_hidh.h"
#include "esp_log.h"
#include "freertos/task.h"
#include "host/ble_hs.h"

static const char *TAG = "bt_hid";

#define SCAN_TASK_STACK 3072
#define SCAN_TASK_PRIORITY 5
#define HIDH_EVENT_STACK 4096

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
#define LOCK() taskENTER_CRITICAL(&s_mux)
#define UNLOCK() taskEXIT_CRITICAL(&s_mux)

static struct {
    bool scanning;
    bool connecting;
    bool host_ready;     /* esp_hidh started */
    esp_hidh_dev_t *dev; /* open keypad, NULL when none */
    bt_hid_candidate_t cand[BT_HID_MAX_CANDIDATES];
    size_t n_cand;
    bool code_valid;
    uint32_t code;
    uint32_t reports;
} k;

static int free_heap(void)
{
    return (int)heap_caps_get_free_size(MALLOC_CAP_8BIT);
}

/* ---- State shared with the GAP callbacks (bt_hid_priv.h) ---- */

/** Device names come from the air: keep UTF-8, drop control characters. Caller holds the lock. */
static void copy_name(char *dst, const uint8_t *name, size_t name_len)
{
    for (size_t i = 0; i < name_len; i++) {
        dst[i] = (name[i] < 0x20 || name[i] == 0x7f) ? '?' : (char)name[i];
    }
    dst[name_len] = '\0';
}

void bt_hid_name_candidate(const uint8_t bda[6], const uint8_t *name, size_t name_len)
{
    if (name == NULL || name_len == 0) {
        return;
    }
    if (name_len > BT_HID_NAME_MAX) {
        name_len = BT_HID_NAME_MAX;
    }
    LOCK();
    for (size_t i = 0; i < k.n_cand; i++) {
        if (memcmp(k.cand[i].bda, bda, sizeof(k.cand[i].bda)) == 0) {
            copy_name(k.cand[i].name, name, name_len);
            break;
        }
    }
    UNLOCK();
}

void bt_hid_add_candidate(const uint8_t bda[6], bool ble, uint8_t addr_type, int8_t rssi, const uint8_t *name,
                          size_t name_len)
{
    if (name_len > BT_HID_NAME_MAX) {
        name_len = BT_HID_NAME_MAX;
    }
    LOCK();
    bt_hid_candidate_t *c = NULL;
    for (size_t i = 0; i < k.n_cand; i++) {
        if (memcmp(k.cand[i].bda, bda, sizeof(k.cand[i].bda)) == 0) {
            c = &k.cand[i];
            break;
        }
    }
    if (c == NULL && k.n_cand < BT_HID_MAX_CANDIDATES) {
        c = &k.cand[k.n_cand++];
        memset(c, 0, sizeof(*c));
        memcpy(c->bda, bda, sizeof(c->bda));
    }
    if (c != NULL) {
        c->ble = ble;
        c->ble_addr_type = addr_type;
        c->rssi = rssi;
        if (name != NULL && name_len > 0) {
            copy_name(c->name, name, name_len);
        }
    }
    UNLOCK();
}

void bt_hid_set_code(uint32_t code)
{
    LOCK();
    k.code = code % BT_HID_PAIRING_CODE_MOD;
    k.code_valid = true;
    UNLOCK();
    ESP_LOGI(TAG, "pairing code ready for the administrator");
}

void bt_hid_clear_code(void)
{
    LOCK();
    k.code_valid = false;
    k.code = 0;
    UNLOCK();
}

bool bt_hid_keypad_scanning(void)
{
    LOCK();
    const bool scanning = k.scanning;
    UNLOCK();
    return scanning;
}

void bt_hid_keypad_status(bool *connected, bool *busy)
{
    LOCK();
    *connected = k.dev != NULL;
    *busy = k.scanning || k.connecting;
    UNLOCK();
}

/* ---- HID host events (esp_hidh event task) ---- */

static void hidh_cb(void *arg, esp_event_base_t base, int32_t id, void *event_data)
{
    (void)arg;
    (void)base;
    const esp_hidh_event_data_t *p = (const esp_hidh_event_data_t *)event_data;
    switch ((esp_hidh_event_t)id) {
    case ESP_HIDH_OPEN_EVENT: {
        const bool ok = p->open.status == ESP_OK && p->open.dev != NULL;
        LOCK();
        k.connecting = false;
        if (ok) {
            k.dev = p->open.dev;
        }
        UNLOCK();
        if (ok) {
            const char *name = esp_hidh_dev_name_get(p->open.dev);
            ESP_LOGI(TAG, "keypad connected: %s", name ? name : "?");
        } else {
            ESP_LOGW(TAG, "keypad connection failed");
        }
        break;
    }
    case ESP_HIDH_INPUT_EVENT:
        LOCK();
        k.reports++;
        UNLOCK();
        break;
    case ESP_HIDH_CLOSE_EVENT: /* esp_hidh frees the device after this callback */
        LOCK();
        if (k.dev == p->close.dev) {
            k.dev = NULL;
        }
        k.connecting = false;
        UNLOCK();
        ESP_LOGI(TAG, "keypad disconnected");
        break;
    default:
        break;
    }
}

/* ---- Keypad scan task: active BLE scan; the button listening pauses meanwhile ---- */

static void scan_task(void *arg)
{
    const uint32_t seconds = (uint32_t)(uintptr_t)arg;
    bt_hid_listen_pause();
    const struct ble_gap_disc_params params = {
        .itvl = 0x50,   /* 50 ms */
        .window = 0x30, /* 30 ms: leaves air time for Wi-Fi */
        .filter_policy = BLE_HCI_SCAN_FILT_NO_WL,
        .passive = 0, /* active: the scan responses carry the names */
        .filter_duplicates = 1,
    };
    xEventGroupClearBits(bt_hid_events, BT_HID_EV_SCAN_DONE);
    const int rc =
        ble_gap_disc(bt_hid_own_addr_type(), (int32_t)(seconds * 1000u), &params, bt_hid_gap_disc_cb, NULL);
    if (rc == 0) {
        xEventGroupWaitBits(bt_hid_events, BT_HID_EV_SCAN_DONE, pdTRUE, pdTRUE, pdMS_TO_TICKS((seconds + 5) * 1000));
    } else {
        ESP_LOGW(TAG, "BLE scan did not start: %d", rc);
    }
    LOCK();
    k.scanning = false;
    const size_t n = k.n_cand;
    UNLOCK();
    ESP_LOGI(TAG, "scan done: %u HID device(s)", (unsigned)n);
    bt_hid_listen_resume();
    vTaskDelete(NULL);
}

static esp_err_t host_init(void)
{
    LOCK();
    const bool ready = k.host_ready;
    UNLOCK();
    if (ready) {
        return ESP_OK;
    }
    const int before = free_heap();
    const esp_hidh_config_t hcfg = {
        .callback = hidh_cb,
        .event_stack_size = HIDH_EVENT_STACK,
        .callback_arg = NULL,
    };
    ESP_RETURN_ON_ERROR(esp_hidh_init(&hcfg), TAG, "HID host init");
    bt_hid_gap_security(); /* esp_hidh_init() set a keyboard-only device: we show the code instead */
    LOCK();
    k.host_ready = true;
    UNLOCK();
    ESP_LOGI(TAG, "keypad host ready: used %d B", before - free_heap());
    return ESP_OK;
}

/* ---- Public API ---- */

esp_err_t bt_hid_scan(uint32_t seconds)
{
    if (seconds < 2 || seconds > BT_HID_SCAN_MAX_S) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!bt_hid_started()) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_RETURN_ON_ERROR(host_init(), TAG, "keypad host");
    LOCK();
    const bool busy = k.scanning || k.connecting;
    if (!busy) {
        k.scanning = true;
        k.n_cand = 0;
    }
    UNLOCK();
    if (busy) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xTaskCreate(scan_task, "bt_scan", SCAN_TASK_STACK, (void *)(uintptr_t)seconds, SCAN_TASK_PRIORITY, NULL) !=
        pdPASS) {
        LOCK();
        k.scanning = false;
        UNLOCK();
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

size_t bt_hid_candidates(bt_hid_candidate_t *out, size_t max)
{
    if (out == NULL) {
        return 0;
    }
    LOCK();
    const size_t n = k.n_cand < max ? k.n_cand : max;
    memcpy(out, k.cand, n * sizeof(*out));
    UNLOCK();
    return n;
}

esp_err_t bt_hid_open(size_t index)
{
    if (!bt_hid_started()) {
        return ESP_ERR_INVALID_STATE;
    }
    ESP_RETURN_ON_ERROR(host_init(), TAG, "keypad host");
    bt_hid_candidate_t c;
    LOCK();
    const bool busy = k.scanning || k.connecting || k.dev != NULL;
    const bool found = index < k.n_cand;
    if (!busy && found) {
        c = k.cand[index];
        k.connecting = true;
    }
    UNLOCK();
    if (busy) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!found) {
        return ESP_ERR_NOT_FOUND;
    }
    /* NimBLE does not connect while it scans; esp_hidh connects, pairs and reads the HID service
       before it returns (up to 30 s when the keypad does not answer). */
    uint8_t addr[6];
    bt_hid_addr_flip(c.bda, addr);
    bt_hid_listen_pause();
    esp_hidh_dev_t *dev = esp_hidh_dev_open(addr, ESP_HID_TRANSPORT_BLE, c.ble_addr_type);
    bt_hid_listen_resume();
    if (dev == NULL) {
        LOCK();
        k.connecting = false;
        UNLOCK();
        return ESP_FAIL;
    }
    return ESP_OK;
}

bool bt_hid_pairing_code(uint32_t *code)
{
    LOCK();
    const bool valid = k.code_valid;
    if (valid && code != NULL) {
        *code = k.code;
    }
    UNLOCK();
    return valid;
}

uint32_t bt_hid_reports(void)
{
    LOCK();
    const uint32_t n = k.reports;
    UNLOCK();
    return n;
}

#endif /* CONFIG_ALZAK_BT_HID */
