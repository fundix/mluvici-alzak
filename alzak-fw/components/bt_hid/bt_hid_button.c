/*
 * Bluetooth button listener (plan M2a): a Shelly BLU Button1 or another BTHome v2 button.
 * Learns one button by its address and ignores every other advertiser. A press is sent several
 * times: the packet id drops the repeats, and for encrypted buttons the counter must grow
 * (replay protection). The Bluetooth callback only queues the press; a task runs the action.
 * The key never leaves RAM and NVS, and presses are not logged one by one.
 */
#include "bt_hid.h"

#include <string.h>
#include "sdkconfig.h"

#if CONFIG_ALZAK_BT_HID /* NimBLE: always BLE */

#include "bt_hid_priv.h"
#include "bthome.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include "freertos/task.h"

static const char *TAG = "bt_button";

#define WORK_QUEUE_LEN 4
#define WORK_TASK_STACK 3072 /* a press used 1.75 KB on the board (btn test, 2026-12-19) */
#define WORK_TASK_PRIORITY 5
#define LEARN_MIN_S 5
#define LEARN_MAX_S 120
#define NO_PID_REPEAT_MS 1000 /* buttons without a packet id: same event within 1 s is a repeat */

typedef struct {
    bool learn; /* bind mac; otherwise run event */
    uint8_t event;
    uint8_t mac[6];
} work_t;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
#define LOCK() taskENTER_CRITICAL(&s_mux)
#define UNLOCK() taskEXIT_CRITICAL(&s_mux)

static struct {
    bool active;
    bool bound;
    uint8_t mac[6];
    bool has_key;
    uint8_t key[BTHOME_KEY_LEN];
    int64_t learn_until_ms;
    bool have_pid;
    uint8_t last_pid;
    bool have_counter;
    uint32_t last_counter;
    uint8_t last_event;
    int64_t last_event_ms;
    uint32_t presses;
    uint32_t rejected;
    bool seen;
    int64_t last_seen_ms;
    int8_t rssi;
    bool encrypted;
    bool has_battery;
    uint8_t battery_pct;
} b;

static QueueHandle_t s_queue;
static TaskHandle_t s_task;
static bt_button_handler_t s_handler;
static void *s_handler_ctx;

static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = p;
    while (n--) {
        *v++ = 0;
    }
}

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* Resets the duplicate and replay state: a new button or a new key starts over. */
static void reset_sequence_locked(void)
{
    b.have_pid = false;
    b.have_counter = false;
    b.last_event = BTHOME_BUTTON_NONE;
}

static bool map_event(uint8_t ev, storage_btn_event_t *out)
{
    switch (ev) {
    case BTHOME_BUTTON_PRESS:
        *out = STORAGE_BTN_PRESS;
        return true;
    case BTHOME_BUTTON_DOUBLE_PRESS:
        *out = STORAGE_BTN_DOUBLE;
        return true;
    case BTHOME_BUTTON_TRIPLE_PRESS:
        *out = STORAGE_BTN_TRIPLE;
        return true;
    case BTHOME_BUTTON_LONG_PRESS:
    case BTHOME_BUTTON_HOLD_PRESS:
    case BTHOME_BUTTON_HOLD_LEGACY:
        *out = STORAGE_BTN_LONG;
        return true;
    default:
        return false;
    }
}

static uint8_t first_event(const bthome_packet_t *p)
{
    for (uint8_t i = 0; i < p->n_buttons; i++) {
        if (p->button[i] != BTHOME_BUTTON_NONE) {
            return p->button[i];
        }
    }
    return BTHOME_BUTTON_NONE;
}

/* Learning mode: an unencrypted button must send a press; an encrypted one cannot be read yet. */
static void learn_candidate(const uint8_t bda[6], esp_err_t err, const bthome_packet_t *p)
{
    const bool press = err == ESP_OK && first_event(p) != BTHOME_BUTTON_NONE;
    const bool encrypted = err == ESP_ERR_INVALID_STATE && p->encrypted;
    if (!press && !encrypted) {
        return;
    }
    work_t w = {.learn = true};
    memcpy(w.mac, bda, 6);
    LOCK();
    const bool still = b.learn_until_ms != 0;
    b.learn_until_ms = 0;
    UNLOCK();
    if (still) {
        xQueueSend(s_queue, &w, 0);
    }
}

void bt_hid_button_on_adv(const uint8_t bda[6], int rssi, const uint8_t *adv, size_t adv_len)
{
    size_t len = 0;
    const uint8_t *data = bthome_find(adv, adv_len, &len);
    if (data == NULL) {
        return;
    }
    const int64_t now = now_ms();
    uint8_t key[BTHOME_KEY_LEN];
    LOCK();
    const bool match = b.active && b.bound && memcmp(b.mac, bda, 6) == 0;
    const bool learning = b.active && b.learn_until_ms > now;
    const bool has_key = match && b.has_key;
    if (has_key) {
        memcpy(key, b.key, sizeof(key));
    }
    UNLOCK();
    if (!match && !learning) {
        return;
    }

    bthome_packet_t p;
    const esp_err_t err = bthome_parse(data, len, bda, has_key ? key : NULL, &p);
    wipe(key, sizeof(key));
    if (!match) {
        learn_candidate(bda, err, &p);
        return;
    }

    const uint8_t ev = err == ESP_OK ? first_event(&p) : BTHOME_BUTTON_NONE;
    bool accept = false;
    LOCK();
    b.seen = true;
    b.last_seen_ms = now;
    b.rssi = (int8_t)rssi;
    b.encrypted = p.encrypted;
    if (err == ESP_OK && p.has_battery) {
        b.has_battery = true;
        b.battery_pct = p.battery_pct;
    }
    const bool downgrade = err == ESP_OK && has_key && !p.encrypted; /* spoofed address without the key */
    const bool replay = err == ESP_OK && p.encrypted && b.have_counter && p.counter <= b.last_counter;
    if (err == ESP_ERR_INVALID_CRC || downgrade || replay) {
        b.rejected++; /* wrong key, tampered, unencrypted or replayed packet */
    } else if (err == ESP_OK && ev != BTHOME_BUTTON_NONE) {
        if (p.encrypted) {
            b.have_counter = true;
            b.last_counter = p.counter;
        }
        if (p.has_packet_id) {
            accept = !b.have_pid || p.packet_id != b.last_pid;
            b.have_pid = true;
            b.last_pid = p.packet_id;
        } else {
            accept = ev != b.last_event || now - b.last_event_ms >= NO_PID_REPEAT_MS;
        }
        b.last_event = ev;
        b.last_event_ms = now;
    }
    storage_btn_event_t event;
    accept = accept && map_event(ev, &event);
    if (accept) {
        b.presses++;
    }
    UNLOCK();
    if (accept) {
        const work_t w = {.learn = false, .event = (uint8_t)event};
        if (xQueueSend(s_queue, &w, 0) != pdTRUE) {
            ESP_LOGW(TAG, "press dropped: the previous ones are still running");
        }
    }
}

static void learn(const uint8_t mac[6])
{
    storage_ble_button_t sb = {0};
    memcpy(sb.mac, mac, 6);
    const esp_err_t err = storage_ble_button_set(&sb);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "saving the button failed: %s", esp_err_to_name(err));
        return;
    }
    LOCK();
    b.bound = true;
    memcpy(b.mac, mac, 6);
    b.has_key = false;
    wipe(b.key, sizeof(b.key));
    b.seen = false;
    reset_sequence_locked();
    UNLOCK();
    ESP_LOGI(TAG, "button learned: %02x:%02x:%02x:%02x:%02x:%02x", mac[0], mac[1], mac[2], mac[3], mac[4],
             mac[5]);
}

static void work_task(void *arg)
{
    (void)arg;
    work_t w;
    for (;;) {
        if (xQueueReceive(s_queue, &w, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (w.learn) {
            learn(w.mac);
        } else if (s_handler != NULL) {
            s_handler((storage_btn_event_t)w.event, s_handler_ctx);
        }
    }
}

esp_err_t bt_hid_button_start(bt_button_handler_t handler, void *ctx)
{
    const int heap_before = (int)heap_caps_get_free_size(MALLOC_CAP_8BIT);
    if (s_queue == NULL) {
        s_queue = xQueueCreate(WORK_QUEUE_LEN, sizeof(work_t));
        ESP_RETURN_ON_FALSE(s_queue != NULL, ESP_ERR_NO_MEM, TAG, "queue");
        ESP_RETURN_ON_FALSE(xTaskCreate(work_task, "bt_button", WORK_TASK_STACK, NULL, WORK_TASK_PRIORITY, &s_task) ==
                                pdPASS,
                            ESP_ERR_NO_MEM, TAG, "task");
    }
    s_handler = handler;
    s_handler_ctx = ctx;

    storage_ble_button_t sb;
    const esp_err_t found = storage_ble_button_get(&sb);
    LOCK();
    b.bound = found == ESP_OK;
    memcpy(b.mac, sb.mac, 6);
    b.has_key = b.bound && sb.has_key;
    memcpy(b.key, sb.key, sizeof(b.key));
    reset_sequence_locked();
    UNLOCK();
    wipe(&sb, sizeof(sb));

    ESP_RETURN_ON_ERROR(bt_hid_start(), TAG, "Bluetooth");
    LOCK();
    b.active = true;
    UNLOCK();
    ESP_RETURN_ON_ERROR(bt_hid_listen(true), TAG, "listening");
    ESP_LOGI(TAG, "listening for %s; Bluetooth and the button use %d B of heap",
             found == ESP_OK ? "the learned button" : "a button to learn (btn learn)",
             heap_before - (int)heap_caps_get_free_size(MALLOC_CAP_8BIT));
    return ESP_OK;
}

esp_err_t bt_hid_button_learn(uint32_t seconds)
{
    if (seconds < LEARN_MIN_S || seconds > LEARN_MAX_S) {
        return ESP_ERR_INVALID_ARG;
    }
    const int64_t until = now_ms() + (int64_t)seconds * 1000;
    LOCK();
    const bool active = b.active;
    if (active) {
        b.learn_until_ms = until;
    }
    UNLOCK();
    return active ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t bt_hid_button_forget(void)
{
    ESP_RETURN_ON_ERROR(storage_ble_button_clear(), TAG, "forget");
    LOCK();
    b.bound = false;
    b.has_key = false;
    wipe(b.key, sizeof(b.key));
    b.seen = false;
    reset_sequence_locked();
    UNLOCK();
    return ESP_OK;
}

esp_err_t bt_hid_button_set_key(const uint8_t *key)
{
    storage_ble_button_t sb;
    esp_err_t err = storage_ble_button_get(&sb);
    if (err == ESP_ERR_NOT_FOUND) {
        return ESP_ERR_INVALID_STATE; /* learn the button first */
    }
    if (err == ESP_OK) {
        sb.has_key = key != NULL;
        if (key != NULL) {
            memcpy(sb.key, key, sizeof(sb.key));
        } else {
            wipe(sb.key, sizeof(sb.key));
        }
        err = storage_ble_button_set(&sb);
    }
    if (err == ESP_OK) {
        LOCK();
        if (b.bound && memcmp(b.mac, sb.mac, 6) == 0) {
            b.has_key = sb.has_key;
            memcpy(b.key, sb.key, sizeof(b.key));
            reset_sequence_locked();
        }
        UNLOCK();
    }
    wipe(&sb, sizeof(sb));
    return err;
}

void bt_hid_button_info(bt_button_info_t *out)
{
    if (out == NULL) {
        return;
    }
    const int64_t now = now_ms();
    LOCK();
    *out = (bt_button_info_t){
        .listening = b.active,
        .learning = b.active && b.learn_until_ms > now,
        .bound = b.bound,
        .has_key = b.has_key,
        .presses = b.presses,
        .rejected = b.rejected,
        .seen = b.seen,
        .last_seen_s = b.seen ? (uint32_t)((now - b.last_seen_ms) / 1000) : 0,
        .rssi = b.rssi,
        .encrypted = b.encrypted,
        .has_battery = b.has_battery,
        .battery_pct = b.battery_pct,
    };
    memcpy(out->mac, b.mac, 6);
    UNLOCK();
    out->task_stack_free = s_task != NULL ? (uint32_t)uxTaskGetStackHighWaterMark(s_task) : 0;
}

esp_err_t bt_hid_button_simulate(storage_btn_event_t event)
{
    if ((unsigned)event >= STORAGE_BTN_EVENTS) {
        return ESP_ERR_INVALID_ARG;
    }
    LOCK();
    const bool active = b.active;
    UNLOCK();
    if (!active) {
        return ESP_ERR_INVALID_STATE;
    }
    const work_t w = {.learn = false, .event = (uint8_t)event};
    return xQueueSend(s_queue, &w, 0) == pdTRUE ? ESP_OK : ESP_ERR_NO_MEM;
}

#else /* no Bluetooth in this build */

esp_err_t bt_hid_button_simulate(storage_btn_event_t event) { (void)event; return ESP_ERR_NOT_SUPPORTED; }

esp_err_t bt_hid_button_start(bt_button_handler_t handler, void *ctx)
{
    (void)handler;
    (void)ctx;
    return ESP_ERR_NOT_SUPPORTED;
}
esp_err_t bt_hid_button_learn(uint32_t seconds) { (void)seconds; return ESP_ERR_NOT_SUPPORTED; }
esp_err_t bt_hid_button_forget(void) { return ESP_ERR_NOT_SUPPORTED; }
esp_err_t bt_hid_button_set_key(const uint8_t *key) { (void)key; return ESP_ERR_NOT_SUPPORTED; }
void bt_hid_button_info(bt_button_info_t *out)
{
    if (out != NULL) {
        memset(out, 0, sizeof(*out));
    }
}

#endif
