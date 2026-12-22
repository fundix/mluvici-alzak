/*
 * mDNS name of the device in the LAN: http://alzak.local/ works after the router hands out
 * another address. A second Alzak in the same network renames itself to alzak-2.local.
 * Station side only (CONFIG_MDNS_PREDEF_NETIF_AP=n): the setup page checks the numeric address
 * of the setup access point in the Origin header.
 */
#include <stdio.h>
#include "esp_check.h"
#include "esp_timer.h"
#include "mdns.h"
#include "network_priv.h"

#define MDNS_HOST          "alzak"
#define HTTP_PORT          80
#define ANNOUNCE_PERIOD_US (50 * 1000000ULL)

static const char *TAG = "network_mdns";

esp_err_t network_priv_mdns_start(const char *instance)
{
    ESP_RETURN_ON_ERROR(mdns_init(), TAG, "init");
    esp_err_t err = mdns_hostname_set(MDNS_HOST);
    if (err == ESP_OK) {
        err = mdns_instance_name_set(instance);
    }
    if (err == ESP_OK) {
        err = mdns_service_add(NULL, "_http", "_tcp", HTTP_PORT, NULL, 0);
    }
    if (err != ESP_OK) {
        mdns_free();
    }
    return err;
}

static void announce(void *sta)
{
    mdns_netif_action(sta, MDNS_EVENT_ANNOUNCE_IP4 | MDNS_EVENT_ANNOUNCE_IP6); /* no-op while offline */
}

/* Queries are multicast, sent once and partly lost while the radio listens for the Bluetooth
 * button: 3 of 14 uncached lookups failed (board, 2026-12-22). Repeated announcements keep the
 * name in the caches of the clients (records live 120 s) without a query. */
static void start_announcing(esp_netif_t *sta)
{
    static esp_timer_handle_t timer;
    if (timer != NULL) {
        return;
    }
    const esp_timer_create_args_t args = {.callback = announce, .arg = sta, .name = "mdns_announce"};
    esp_err_t err = esp_timer_create(&args, &timer);
    if (err == ESP_OK) {
        err = esp_timer_start_periodic(timer, ANNOUNCE_PERIOD_US);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "no repeated announcements: %s", esp_err_to_name(err));
    }
}

void network_priv_mdns_connected(esp_netif_t *sta)
{
    start_announcing(sta);
    /* The responder cannot say "no IPv6 address", so macOS waited 5 s for one on every lookup
     * (board, 2026-12-22). A link-local address answers it; it is not reachable from outside the
     * LAN. The address is lost with the connection, so this runs after each one. */
    esp_err_t err = esp_netif_create_ip6_linklocal(sta);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "no IPv6 link-local address (%s): slow alzak.local lookups", esp_err_to_name(err));
    }
}

void network_priv_mdns_host(char *out, size_t out_size)
{
    char name[MDNS_NAME_BUF_LEN] = {0};
    if (mdns_hostname_get(name) == ESP_OK && name[0] != '\0') {
        snprintf(out, out_size, "%s.local", name);
    } else {
        out[0] = '\0';
    }
}
