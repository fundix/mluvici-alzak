#pragma once

/*
 * Connection state machine of the network component, free of esp_wifi calls (internal header,
 * public only for the unit tests). The Wi-Fi task feeds it events with a monotonic clock in
 * microseconds and performs the returned actions; the access point follows network_sm_ap_wanted().
 */

#include <stdbool.h>
#include <stdint.h>
#include "network.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NETWORK_BACKOFF_FIRST_MS 1000u  /* first retry after a disconnect */
#define NETWORK_BACKOFF_MAX_MS   60000u /* the delay doubles up to this */
/* After fresh credentials connect, the access point stays this long so the setup page can
 * show the result and the address; 0 closes it at once. */
#define NETWORK_AP_LINGER_S      120u
/* New credentials wait this long for the old link to drop before they are applied anyway. */
#define NETWORK_RECONFIG_TIMEOUT_MS 3000u
/* A connection attempt (association and DHCP) that takes longer is abandoned and retried. */
#define NETWORK_CONNECT_TIMEOUT_MS  30000u

typedef enum {
    NETWORK_ACT_NONE = 0,
    NETWORK_ACT_CONNECT = 1u << 0,    /* esp_wifi_connect() */
    NETWORK_ACT_DISCONNECT = 1u << 1, /* esp_wifi_disconnect(), then wait for the disconnect */
    NETWORK_ACT_LOAD_STA = 1u << 2,   /* load the stored credentials into the station config */
} network_action_t;

typedef struct {
    bool configured;         /* credentials stored */
    bool fresh;              /* saved through the setup page and not connected yet */
    bool ever_connected;     /* since boot */
    bool reconfig_pending;   /* new credentials wait for the old link to drop */
    network_wifi_state_t wifi;
    uint32_t backoff_ms;     /* delay of the retry after the next failure */
    uint32_t retry_delay_ms; /* delay of the scheduled retry */
    uint32_t reconnects;     /* successful connections after the first one since boot */
    int64_t retry_at_us;     /* 0: no retry scheduled */
    int64_t connect_until_us; /* 0: no attempt running */
    int64_t reconfig_until_us;
    int64_t service_until_us; /* 0: service mode off */
    int64_t linger_until_us;  /* 0: no linger */
} network_sm_t;

/** Delay after the given one: doubles, capped at NETWORK_BACKOFF_MAX_MS; 0 → the first delay. */
uint32_t network_backoff_next(uint32_t delay_ms);

/**
 * The access point decision: open while unconfigured, while fresh credentials have not
 * connected, during service mode and during the linger after the first connection.
 */
bool network_ap_wanted(bool configured, bool fresh, bool service, bool linger);

/** Remaining whole seconds (rounded up) until deadline_us; 0 when past or deadline_us is 0. */
uint32_t network_remaining_s(int64_t deadline_us, int64_t now_us);

void network_sm_init(network_sm_t *sm, bool configured, int64_t now_us);

/* Events. Each returns a mask of network_action_t the caller performs in this order:
 * LOAD_STA, DISCONNECT, CONNECT. */
unsigned network_sm_sta_started(network_sm_t *sm, int64_t now_us);
unsigned network_sm_got_ip(network_sm_t *sm, int64_t now_us);
unsigned network_sm_lost_ip(network_sm_t *sm, int64_t now_us);
unsigned network_sm_disconnected(network_sm_t *sm, int64_t now_us);
/** The setup page stored new credentials. sta_running: the station interface is enabled. */
unsigned network_sm_credentials_saved(network_sm_t *sm, bool sta_running, int64_t now_us);
/** The caller could not start a connection attempt: schedule a retry like a disconnect. */
unsigned network_sm_connect_failed(network_sm_t *sm, int64_t now_us);
/** Opens (or extends) service mode for NETWORK_SERVICE_MINUTES. */
void network_sm_enter_service(network_sm_t *sm, int64_t now_us);
/** Handles expired deadlines (retry, reconfiguration, connect timeout, service mode, linger). */
unsigned network_sm_tick(network_sm_t *sm, int64_t now_us);

bool network_sm_ap_wanted(const network_sm_t *sm, int64_t now_us);
/** Earliest pending deadline in microseconds, INT64_MAX when there is none. */
int64_t network_sm_next_deadline(const network_sm_t *sm);
uint32_t network_sm_service_remaining_s(const network_sm_t *sm, int64_t now_us);
/** Milliseconds until the scheduled retry (rounded up), 0 when none is scheduled. */
uint32_t network_sm_retry_in_ms(const network_sm_t *sm, int64_t now_us);

#ifdef __cplusplus
}
#endif
