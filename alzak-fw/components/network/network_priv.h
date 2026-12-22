#pragma once

/* Shared between network.c (Wi-Fi task), network_http.c (setup page) and network_mdns.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_netif.h"

/** Announces alzak.local and the web UI in the LAN. Needs the default event loop and the station netif. */
esp_err_t network_priv_mdns_start(const char *instance);

/** Call after each connection of the station: IPv6 address and announcements for quick lookups. */
void network_priv_mdns_connected(esp_netif_t *sta);

/** Current mDNS name with ".local" (it changes when the name is taken); "" while mDNS is off. */
void network_priv_mdns_host(char *out, size_t out_size);

/** The setup page stored new credentials: the station reconnects with them, the AP stays. */
esp_err_t network_priv_credentials_saved(void);

/** Address and netmask of the setup access point (network byte order); false while it is off. */
bool network_priv_ap_addr(uint32_t *ip, uint32_t *mask);
