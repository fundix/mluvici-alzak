#pragma once

/*
 * Wi-Fi of the Alzak firmware (plan M1).
 *  - No stored credentials: setup access point "Alzak-XXXX" (WPA2, password from
 *    STORAGE_SECRET_SOFTAP_PASSWORD, XXXX = last MAC bytes) with the setup page at
 *    http://192.168.4.1/setup, which stores the credentials in NVS.
 *  - Credentials stored: station mode. The access point goes off once the station is connected.
 *    After a disconnect the station retries with a growing delay (1 s doubling up to 60 s)
 *    and never forgets the credentials. A clip that plays is not affected.
 *  - Service mode (button held 8 s): the setup access point and page for NETWORK_SERVICE_MINUTES
 *    while the station keeps running. Sounds and settings stay untouched.
 *  - New credentials that do not connect keep the access point open, so they can be corrected.
 */

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_http_server.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NETWORK_SERVICE_MINUTES 10
#define NETWORK_SETUP_PATH      "/setup"

typedef enum {
    NETWORK_WIFI_UNCONFIGURED, /* no credentials: setup access point only */
    NETWORK_WIFI_CONNECTING,
    NETWORK_WIFI_CONNECTED,
    NETWORK_WIFI_RETRYING,     /* lost or failed, waiting for the next attempt */
} network_wifi_state_t;

typedef struct {
    network_wifi_state_t wifi;
    char ssid[33];               /* configured network, "" if none */
    char ip[16];                 /* "" when not connected */
    int8_t rssi;                 /* 0 when not connected */
    uint32_t reconnects;         /* successful reconnections since boot */
    uint32_t retry_in_ms;        /* for NETWORK_WIFI_RETRYING */
    bool ap_active;
    char ap_ssid[33];
    uint32_t service_remaining_s; /* 0 when service mode is off */
    char host[72];               /* mDNS name "alzak.local", "" when not connected */
} network_status_t;

/** Starts Wi-Fi as described above. Needs storage_init(). Does not block. */
esp_err_t network_start(void);

void network_get_status(network_status_t *out);

/** Opens the setup access point for NETWORK_SERVICE_MINUTES (restarts the timer if already open). */
esp_err_t network_enter_service_mode(void);

/**
 * Registers GET and POST NETWORK_SETUP_PATH on the shared HTTP server (the page is in Czech).
 * POST is accepted only from clients of the setup access point; the station side gets 403.
 */
esp_err_t network_register_http(httpd_handle_t server);

#ifdef __cplusplus
}
#endif
