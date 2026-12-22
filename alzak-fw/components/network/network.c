/*
 * Wi-Fi of the Alzak firmware (plan M1): station with back-off, setup access point and
 * service mode. Event handlers only queue commands; the network task owns every esp_wifi call
 * that changes the mode or the configuration, so no handler blocks and audio never waits.
 * The decisions themselves live in network_sm.c.
 */
#include <ctype.h>
#include <inttypes.h>
#include <string.h>
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "network.h"
#include "network_form.h"
#include "network_priv.h"
#include "network_sm.h"
#include "storage.h"

#define NETWORK_TASK_STACK 4096
#define NETWORK_TASK_PRIO  5
#define NETWORK_QUEUE_LEN  16
#define AP_CHANNEL         1
#define AP_MAX_CLIENTS     2
#define WIFI_COUNTRY       "CZ" /* channels 1-13; follows the router's country IE (802.11d) */

static const char *TAG = "network";

typedef enum {
    CMD_STA_START,
    CMD_GOT_IP,
    CMD_LOST_IP,
    CMD_DISCONNECTED,
    CMD_CREDENTIALS,
    CMD_SERVICE,
} cmd_type_t;

typedef struct {
    cmd_type_t type;
    uint32_t ip;    /* CMD_GOT_IP, network byte order */
    uint8_t reason; /* CMD_DISCONNECTED */
} cmd_t;

/* Read by other tasks: guarded by s_lock (short critical sections, no calls inside). */
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static network_sm_t s_sm;
static char s_ssid[STORAGE_WIFI_SSID_MAX + 1];
static uint32_t s_sta_ip;
static bool s_ap_active;
static char s_ap_ssid[33];

/* Set up by network_start(), afterwards owned by the network task. */
static QueueHandle_t s_queue;
static esp_netif_t *s_ap_netif;
static esp_netif_t *s_sta_netif;
static wifi_mode_t s_mode = WIFI_MODE_NULL;
static bool s_wifi_running;
static bool s_ap_ready; /* s_ap_cfg holds the stored access point password */
static wifi_config_t s_ap_cfg;

static bool mode_has_ap(wifi_mode_t mode)
{
    return mode == WIFI_MODE_AP || mode == WIFI_MODE_APSTA;
}

static bool mode_has_sta(wifi_mode_t mode)
{
    return mode == WIFI_MODE_STA || mode == WIFI_MODE_APSTA;
}

static void fill_ap_config(wifi_config_t *cfg, const char *password)
{
    memset(cfg, 0, sizeof(*cfg));
    size_t ssid_len = strnlen(s_ap_ssid, sizeof(cfg->ap.ssid));
    memcpy(cfg->ap.ssid, s_ap_ssid, ssid_len);
    cfg->ap.ssid_len = (uint8_t)ssid_len;
    memcpy(cfg->ap.password, password, strnlen(password, sizeof(cfg->ap.password) - 1));
    cfg->ap.channel = AP_CHANNEL;
    cfg->ap.authmode = WIFI_AUTH_WPA2_PSK;
    cfg->ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;
    cfg->ap.max_connection = AP_MAX_CLIENTS;
}

/* Until the real password is known the driver holds a WPA2 config with a random password,
 * so no mode change can ever start an open access point. */
static void fill_locked_ap_config(wifi_config_t *cfg)
{
    static const char alphabet[] = "abcdefghijkmnpqrstuvwxyz23456789";
    char password[25];
    for (size_t i = 0; i < sizeof(password) - 1; i++) {
        password[i] = alphabet[esp_random() % (sizeof(alphabet) - 1)];
    }
    password[sizeof(password) - 1] = '\0';
    fill_ap_config(cfg, password);
    network_secure_zero(password, sizeof(password));
}

/* Without the stored password the access point never opens (no open network as fallback). */
static bool load_ap_password(void)
{
    char password[STORAGE_SECRET_MAX + 1] = {0};
    esp_err_t err = storage_secret_get(STORAGE_SECRET_SOFTAP_PASSWORD, password, sizeof(password));
    size_t len = strnlen(password, sizeof(password));
    bool ok = err == ESP_OK && len >= NETWORK_PASSWORD_MIN && len <= NETWORK_PASSWORD_MAX;
    if (ok) {
        fill_ap_config(&s_ap_cfg, password);
        s_ap_ready = true;
    } else {
        ESP_LOGE(TAG, "no usable setup access point password (%s): the access point stays off",
                 esp_err_to_name(err));
    }
    network_secure_zero(password, sizeof(password));
    return ok;
}

/* Loads the stored credentials into the station config. Never logs them. */
static bool load_sta_config(void)
{
    storage_wifi_t creds;
    wifi_config_t cfg;
    memset(&creds, 0, sizeof(creds));
    memset(&cfg, 0, sizeof(cfg));
    esp_err_t err = storage_wifi_get(&creds);
    if (err == ESP_OK) {
        memcpy(cfg.sta.ssid, creds.ssid, strnlen(creds.ssid, sizeof(cfg.sta.ssid)));
        memcpy(cfg.sta.password, creds.password, strnlen(creds.password, sizeof(cfg.sta.password)));
        /* No downgrade to an open or WEP network of the same name. */
        cfg.sta.threshold.authmode = creds.password[0] != '\0' ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
        cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;      /* offices often run several APs */
        cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
        err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
        taskENTER_CRITICAL(&s_lock);
        memcpy(s_ssid, creds.ssid, sizeof(s_ssid));
        s_ssid[sizeof(s_ssid) - 1] = '\0';
        taskEXIT_CRITICAL(&s_lock);
    }
    network_secure_zero(&creds, sizeof(creds));
    network_secure_zero(&cfg, sizeof(cfg));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "station config not loaded: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

static esp_err_t apply_mode(bool sta, bool ap)
{
    /* With nothing to do the idle station keeps the radio on: a password storage creates
     * later (service mode) still gets true random numbers. */
    wifi_mode_t want = (ap && !sta) ? WIFI_MODE_AP : (ap ? WIFI_MODE_APSTA : WIFI_MODE_STA);
    esp_err_t err;
    if (want != s_mode) {
        err = esp_wifi_set_mode(want);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "mode change failed: %s", esp_err_to_name(err));
            return err;
        }
        if (mode_has_ap(want) && !mode_has_ap(s_mode)) {
            /* Newly enabled: make sure the driver uses our config, not a default one. */
            err = esp_wifi_set_config(WIFI_IF_AP, &s_ap_cfg);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "access point config rejected: %s", esp_err_to_name(err));
            }
        }
        if (mode_has_ap(want) != mode_has_ap(s_mode)) {
            ESP_LOGI(TAG, "setup access point %s %s", s_ap_ssid, mode_has_ap(want) ? "on" : "off");
        }
        s_mode = want;
    }
    taskENTER_CRITICAL(&s_lock);
    s_ap_active = s_wifi_running && mode_has_ap(s_mode);
    taskEXIT_CRITICAL(&s_lock);
    return ESP_OK;
}

static void post(const cmd_t *cmd)
{
    if (xQueueSend(s_queue, cmd, 0) != pdTRUE) {
        ESP_LOGW(TAG, "command queue full, command %d dropped", (int)cmd->type);
    }
}

/* Runs in the event loop task: copy what is needed and hand over, nothing else. */
static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    cmd_t cmd = {0};
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        cmd.type = CMD_STA_START;
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        cmd.type = CMD_DISCONNECTED;
        cmd.reason = ((const wifi_event_sta_disconnected_t *)data)->reason;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        cmd.type = CMD_GOT_IP;
        cmd.ip = ((const ip_event_got_ip_t *)data)->ip_info.ip.addr;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
        cmd.type = CMD_LOST_IP;
    } else {
        return;
    }
    post(&cmd);
}

/* Called inside s_lock: state machine only. */
static unsigned dispatch(const cmd_t *cmd, bool sta_running, int64_t now)
{
    switch (cmd->type) {
    case CMD_STA_START:
        return network_sm_sta_started(&s_sm, now);
    case CMD_GOT_IP:
        s_sta_ip = cmd->ip;
        return network_sm_got_ip(&s_sm, now);
    case CMD_LOST_IP:
        s_sta_ip = 0;
        return network_sm_lost_ip(&s_sm, now);
    case CMD_DISCONNECTED:
        s_sta_ip = 0;
        return network_sm_disconnected(&s_sm, now);
    case CMD_CREDENTIALS:
        return network_sm_credentials_saved(&s_sm, sta_running, now);
    case CMD_SERVICE:
        if (s_ap_ready) {
            network_sm_enter_service(&s_sm, now);
        }
        return NETWORK_ACT_NONE;
    }
    return NETWORK_ACT_NONE;
}

static void log_command(const cmd_t *cmd, const network_sm_t *sm)
{
    switch (cmd->type) {
    case CMD_GOT_IP:
        if (sm->wifi == NETWORK_WIFI_CONNECTED) {
            esp_ip4_addr_t addr = {.addr = cmd->ip};
            ESP_LOGI(TAG, "connected, address " IPSTR ", reconnects %" PRIu32, IP2STR(&addr), sm->reconnects);
        }
        break;
    case CMD_DISCONNECTED:
        if (sm->wifi == NETWORK_WIFI_RETRYING) {
            ESP_LOGW(TAG, "disconnected (reason %u), next attempt in %" PRIu32 " ms", cmd->reason,
                     sm->retry_delay_ms);
        }
        break;
    case CMD_CREDENTIALS:
        ESP_LOGI(TAG, "new credentials stored, reconnecting");
        break;
    case CMD_SERVICE:
        if (s_ap_ready) {
            ESP_LOGI(TAG, "service mode for %d min", NETWORK_SERVICE_MINUTES);
        } else {
            ESP_LOGE(TAG, "service mode unavailable: no access point password");
        }
        break;
    default:
        break;
    }
}

static void perform(unsigned act, const network_sm_t *sm, int64_t now)
{
    apply_mode(sm->configured, s_ap_ready && network_sm_ap_wanted(sm, now));
    if (act & NETWORK_ACT_LOAD_STA) {
        load_sta_config();
    }
    if (act & NETWORK_ACT_DISCONNECT) {
        if (sm->wifi == NETWORK_WIFI_RETRYING) {
            ESP_LOGW(TAG, "connection attempt timed out, next in %" PRIu32 " ms", sm->retry_delay_ms);
        }
        esp_err_t err = esp_wifi_disconnect();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "disconnect: %s", esp_err_to_name(err));
        }
    }
    if (act & NETWORK_ACT_CONNECT) {
        esp_err_t err = esp_wifi_connect();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "connection attempt not started: %s", esp_err_to_name(err));
            taskENTER_CRITICAL(&s_lock);
            network_sm_connect_failed(&s_sm, esp_timer_get_time());
            taskEXIT_CRITICAL(&s_lock);
        }
    }
}

static TickType_t ticks_until(int64_t deadline_us)
{
    if (deadline_us == INT64_MAX) {
        return portMAX_DELAY;
    }
    const int64_t us_per_tick = 1000000LL / configTICK_RATE_HZ;
    int64_t left = deadline_us - esp_timer_get_time();
    if (left <= 0) {
        return 0;
    }
    int64_t ticks = (left + us_per_tick - 1) / us_per_tick;
    return ticks >= (int64_t)portMAX_DELAY ? portMAX_DELAY - 1 : (TickType_t)ticks;
}

static void network_task(void *arg)
{
    (void)arg;
    for (;;) {
        taskENTER_CRITICAL(&s_lock);
        int64_t deadline = network_sm_next_deadline(&s_sm);
        taskEXIT_CRITICAL(&s_lock);

        cmd_t cmd;
        bool have = xQueueReceive(s_queue, &cmd, ticks_until(deadline)) == pdTRUE;
        if (have && cmd.type == CMD_SERVICE && !s_ap_ready) {
            load_ap_password(); /* storage may have failed at boot */
        }
        int64_t now = esp_timer_get_time();
        network_sm_t snapshot;
        taskENTER_CRITICAL(&s_lock);
        unsigned act = have ? dispatch(&cmd, mode_has_sta(s_mode), now) : NETWORK_ACT_NONE;
        act |= network_sm_tick(&s_sm, now);
        snapshot = s_sm;
        taskEXIT_CRITICAL(&s_lock);

        if (have) {
            log_command(&cmd, &snapshot);
            if (cmd.type == CMD_GOT_IP) {
                network_priv_mdns_connected(s_sta_netif);
            }
        }
        perform(act, &snapshot, now);
    }
}

esp_err_t network_start(void)
{
    if (s_queue != NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    s_queue = xQueueCreate(NETWORK_QUEUE_LEN, sizeof(cmd_t));
    ESP_RETURN_ON_FALSE(s_queue != NULL, ESP_ERR_NO_MEM, TAG, "queue");
    s_ap_netif = esp_netif_create_default_wifi_ap();
    s_sta_netif = esp_netif_create_default_wifi_sta();
    ESP_RETURN_ON_FALSE(s_ap_netif != NULL && s_sta_netif != NULL, ESP_FAIL, TAG, "netif");

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&init_cfg), TAG, "Wi-Fi init");
    /* The credentials live in storage only, not in the driver's own NVS namespace. */
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "Wi-Fi storage");
    err = esp_wifi_set_country_code(WIFI_COUNTRY, true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "country code: %s", esp_err_to_name(err));
    }
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_START, on_event, NULL), TAG, "events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, on_event, NULL), TAG, "events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL), TAG, "events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_LOST_IP, on_event, NULL), TAG, "events");

    uint8_t mac[6];
    ESP_RETURN_ON_ERROR(esp_read_mac(mac, ESP_MAC_WIFI_STA), TAG, "MAC");
    char ap_ssid[sizeof(s_ap_ssid)] = {0};
    network_ap_ssid_from_mac(mac, ap_ssid, sizeof(ap_ssid));
    char hostname[sizeof(ap_ssid)];
    for (size_t i = 0; i < sizeof(hostname); i++) {
        hostname[i] = (char)tolower((unsigned char)ap_ssid[i]); /* "alzak-xxxx" in DHCP leases */
    }
    esp_netif_set_hostname(s_sta_netif, hostname);
    /* Before the radio starts: the responder follows the station's own IP events. */
    err = network_priv_mdns_start(ap_ssid);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "mDNS unavailable (%s): use the IP address", esp_err_to_name(err));
    }
    taskENTER_CRITICAL(&s_lock);
    memcpy(s_ap_ssid, ap_ssid, sizeof(s_ap_ssid));
    taskEXIT_CRITICAL(&s_lock);

    storage_wifi_t creds;
    err = storage_wifi_get(&creds);
    bool configured = err == ESP_OK && creds.ssid[0] != '\0';
    network_secure_zero(&creds, sizeof(creds));
    if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {
        ESP_LOGE(TAG, "credentials unreadable (%s): setup access point only", esp_err_to_name(err));
    }
    /* Both configs go in before the radio starts: APSTA enables both interfaces. The access
     * point holds a locked config until its real password is read below. */
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_APSTA), TAG, "mode");
    s_mode = WIFI_MODE_APSTA;
    wifi_config_t ap_cfg;
    fill_locked_ap_config(&ap_cfg);
    err = esp_wifi_set_config(WIFI_IF_AP, &ap_cfg);
    network_secure_zero(&ap_cfg, sizeof(ap_cfg));
    ESP_RETURN_ON_ERROR(err, TAG, "access point config");
    configured = configured && load_sta_config();

    /* The radio runs (station only, no access point yet) before the first storage_secret_get():
     * storage creates the AP password lazily with esp_fill_random(), which is truly random
     * only while RF is on. apply_mode() then loads the real AP config as the AP comes on. */
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");
    s_mode = WIFI_MODE_STA;
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "Wi-Fi start");
    s_wifi_running = true;
    load_ap_password();

    int64_t now = esp_timer_get_time();
    taskENTER_CRITICAL(&s_lock);
    network_sm_init(&s_sm, configured, now);
    bool ap = s_ap_ready && network_sm_ap_wanted(&s_sm, now);
    taskEXIT_CRITICAL(&s_lock);
    ESP_RETURN_ON_ERROR(apply_mode(configured, ap), TAG, "start");
    ESP_RETURN_ON_FALSE(xTaskCreate(network_task, "network", NETWORK_TASK_STACK, NULL, NETWORK_TASK_PRIO,
                                    NULL) == pdPASS, ESP_ERR_NO_MEM, TAG, "task");
    ESP_LOGI(TAG, "%s", configured ? "station mode" : "no credentials: setup access point only");
    return ESP_OK;
}

void network_get_status(network_status_t *out)
{
    memset(out, 0, sizeof(*out));
    int64_t now = esp_timer_get_time();
    taskENTER_CRITICAL(&s_lock);
    out->wifi = s_sm.wifi;
    memcpy(out->ssid, s_ssid, sizeof(out->ssid));
    uint32_t ip = s_sta_ip;
    out->reconnects = s_sm.reconnects;
    out->retry_in_ms = s_sm.wifi == NETWORK_WIFI_RETRYING ? network_sm_retry_in_ms(&s_sm, now) : 0;
    out->ap_active = s_ap_active;
    memcpy(out->ap_ssid, s_ap_ssid, sizeof(out->ap_ssid));
    out->service_remaining_s = network_sm_service_remaining_s(&s_sm, now);
    taskEXIT_CRITICAL(&s_lock);
    out->ssid[sizeof(out->ssid) - 1] = '\0';
    out->ap_ssid[sizeof(out->ap_ssid) - 1] = '\0';

    if (out->wifi == NETWORK_WIFI_CONNECTED && ip != 0) {
        esp_ip4_addr_t addr = {.addr = ip};
        snprintf(out->ip, sizeof(out->ip), IPSTR, IP2STR(&addr));
        network_priv_mdns_host(out->host, sizeof(out->host));
        wifi_ap_record_t record;
        if (esp_wifi_sta_get_ap_info(&record) == ESP_OK) {
            out->rssi = record.rssi;
        }
    }
}

static esp_err_t send_command(cmd_type_t type)
{
    if (s_queue == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    cmd_t cmd = {.type = type};
    return xQueueSend(s_queue, &cmd, pdMS_TO_TICKS(100)) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t network_enter_service_mode(void)
{
    return send_command(CMD_SERVICE);
}

esp_err_t network_priv_credentials_saved(void)
{
    return send_command(CMD_CREDENTIALS);
}

bool network_priv_ap_addr(uint32_t *ip, uint32_t *mask)
{
    taskENTER_CRITICAL(&s_lock);
    bool active = s_ap_active;
    taskEXIT_CRITICAL(&s_lock);
    esp_netif_ip_info_t info;
    if (!active || s_ap_netif == NULL || esp_netif_get_ip_info(s_ap_netif, &info) != ESP_OK) {
        return false;
    }
    *ip = info.ip.addr;
    *mask = info.netmask.addr;
    return true;
}
