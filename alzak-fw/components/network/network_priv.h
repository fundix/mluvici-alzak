#pragma once

/* Shared between network.c (Wi-Fi task) and network_http.c (setup page). */

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/** The setup page stored new credentials: the station reconnects with them, the AP stays. */
esp_err_t network_priv_credentials_saved(void);

/** Address and netmask of the setup access point (network byte order); false while it is off. */
bool network_priv_ap_addr(uint32_t *ip, uint32_t *mask);
