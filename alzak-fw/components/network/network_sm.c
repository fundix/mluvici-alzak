/* Connection state machine of the network component: pure logic, no esp_wifi calls. */
#include <stdint.h>
#include <string.h>
#include "network_sm.h"

#define US_PER_MS 1000LL
#define US_PER_S  1000000LL

uint32_t network_backoff_next(uint32_t delay_ms)
{
    if (delay_ms == 0) {
        return NETWORK_BACKOFF_FIRST_MS;
    }
    if (delay_ms >= NETWORK_BACKOFF_MAX_MS / 2) {
        return NETWORK_BACKOFF_MAX_MS;
    }
    return delay_ms * 2;
}

bool network_ap_wanted(bool configured, bool fresh, bool service, bool linger)
{
    return !configured || fresh || service || linger;
}

uint32_t network_remaining_s(int64_t deadline_us, int64_t now_us)
{
    if (deadline_us == 0 || deadline_us <= now_us) {
        return 0;
    }
    int64_t left = deadline_us - now_us;
    return (uint32_t)((left + US_PER_S - 1) / US_PER_S);
}

static void cancel_retry(network_sm_t *sm)
{
    sm->retry_at_us = 0;
    sm->retry_delay_ms = 0;
}

/* An attempt starts (or the station waits for its start event to begin one). */
static void connecting(network_sm_t *sm, int64_t now_us)
{
    cancel_retry(sm);
    sm->wifi = NETWORK_WIFI_CONNECTING;
    sm->connect_until_us = now_us + (int64_t)NETWORK_CONNECT_TIMEOUT_MS * US_PER_MS;
}

void network_sm_init(network_sm_t *sm, bool configured, int64_t now_us)
{
    memset(sm, 0, sizeof(*sm));
    sm->configured = configured;
    sm->wifi = NETWORK_WIFI_UNCONFIGURED;
    sm->backoff_ms = NETWORK_BACKOFF_FIRST_MS;
    if (configured) {
        connecting(sm, now_us);
    }
}

static void schedule_retry(network_sm_t *sm, int64_t now_us)
{
    sm->connect_until_us = 0;
    sm->wifi = NETWORK_WIFI_RETRYING;
    sm->retry_delay_ms = sm->backoff_ms;
    sm->retry_at_us = now_us + (int64_t)sm->backoff_ms * US_PER_MS;
    sm->backoff_ms = network_backoff_next(sm->backoff_ms);
}

static unsigned apply_credentials(network_sm_t *sm, int64_t now_us)
{
    sm->reconfig_pending = false;
    sm->reconfig_until_us = 0;
    connecting(sm, now_us);
    return NETWORK_ACT_LOAD_STA | NETWORK_ACT_CONNECT;
}

unsigned network_sm_sta_started(network_sm_t *sm, int64_t now_us)
{
    if (!sm->configured || sm->reconfig_pending || sm->wifi == NETWORK_WIFI_CONNECTED) {
        return NETWORK_ACT_NONE;
    }
    connecting(sm, now_us);
    return NETWORK_ACT_CONNECT;
}

unsigned network_sm_got_ip(network_sm_t *sm, int64_t now_us)
{
    /* While new credentials wait, an address still belongs to the old network. */
    if (!sm->configured || sm->reconfig_pending || sm->wifi == NETWORK_WIFI_CONNECTED) {
        return NETWORK_ACT_NONE;
    }
    if (sm->ever_connected) {
        sm->reconnects++;
    }
    sm->ever_connected = true;
    sm->wifi = NETWORK_WIFI_CONNECTED;
    sm->connect_until_us = 0;
    sm->backoff_ms = NETWORK_BACKOFF_FIRST_MS;
    cancel_retry(sm);
    if (sm->fresh) {
        sm->fresh = false;
        sm->linger_until_us = NETWORK_AP_LINGER_S ? now_us + (int64_t)NETWORK_AP_LINGER_S * US_PER_S : 0;
    }
    return NETWORK_ACT_NONE;
}

unsigned network_sm_lost_ip(network_sm_t *sm, int64_t now_us)
{
    if (sm->wifi == NETWORK_WIFI_CONNECTED) {
        connecting(sm, now_us); /* still associated, DHCP keeps trying */
    }
    return NETWORK_ACT_NONE;
}

unsigned network_sm_disconnected(network_sm_t *sm, int64_t now_us)
{
    if (!sm->configured) {
        return NETWORK_ACT_NONE;
    }
    if (sm->reconfig_pending) {
        return apply_credentials(sm, now_us);
    }
    if (sm->wifi == NETWORK_WIFI_RETRYING) {
        return NETWORK_ACT_NONE; /* duplicate event: the retry is already scheduled */
    }
    schedule_retry(sm, now_us);
    return NETWORK_ACT_NONE;
}

unsigned network_sm_credentials_saved(network_sm_t *sm, bool sta_running, int64_t now_us)
{
    sm->configured = true;
    sm->fresh = true;
    sm->linger_until_us = 0;
    sm->backoff_ms = NETWORK_BACKOFF_FIRST_MS;
    cancel_retry(sm);
    if (!sta_running) {
        /* The station starts with the next mode change; its start event connects. */
        sm->reconfig_pending = false;
        sm->reconfig_until_us = 0;
        connecting(sm, now_us);
        return NETWORK_ACT_LOAD_STA;
    }
    if (sm->wifi == NETWORK_WIFI_CONNECTING || sm->wifi == NETWORK_WIFI_CONNECTED) {
        sm->reconfig_pending = true;
        sm->reconfig_until_us = now_us + (int64_t)NETWORK_RECONFIG_TIMEOUT_MS * US_PER_MS;
        return NETWORK_ACT_DISCONNECT;
    }
    return apply_credentials(sm, now_us);
}

unsigned network_sm_connect_failed(network_sm_t *sm, int64_t now_us)
{
    if (!sm->configured) {
        return NETWORK_ACT_NONE;
    }
    sm->reconfig_pending = false;
    sm->reconfig_until_us = 0;
    schedule_retry(sm, now_us);
    return NETWORK_ACT_NONE;
}

void network_sm_enter_service(network_sm_t *sm, int64_t now_us)
{
    sm->service_until_us = now_us + (int64_t)NETWORK_SERVICE_MINUTES * 60 * US_PER_S;
}

unsigned network_sm_tick(network_sm_t *sm, int64_t now_us)
{
    unsigned act = NETWORK_ACT_NONE;
    if (sm->service_until_us != 0 && now_us >= sm->service_until_us) {
        sm->service_until_us = 0;
    }
    if (sm->linger_until_us != 0 && now_us >= sm->linger_until_us) {
        sm->linger_until_us = 0;
    }
    if (sm->reconfig_pending && now_us >= sm->reconfig_until_us) {
        act |= apply_credentials(sm, now_us); /* the old link never reported its end */
    } else if (!sm->reconfig_pending && sm->wifi == NETWORK_WIFI_CONNECTING &&
               sm->connect_until_us != 0 && now_us >= sm->connect_until_us) {
        /* No address and no disconnect event: give up this attempt and retry later. */
        schedule_retry(sm, now_us);
        act |= NETWORK_ACT_DISCONNECT;
    }
    if (sm->retry_at_us != 0 && now_us >= sm->retry_at_us) {
        connecting(sm, now_us);
        act |= NETWORK_ACT_CONNECT;
    }
    return act;
}

bool network_sm_ap_wanted(const network_sm_t *sm, int64_t now_us)
{
    bool service = sm->service_until_us != 0 && now_us < sm->service_until_us;
    bool linger = sm->linger_until_us != 0 && now_us < sm->linger_until_us;
    return network_ap_wanted(sm->configured, sm->fresh, service, linger);
}

static int64_t earlier(int64_t current, int64_t deadline_us)
{
    return (deadline_us != 0 && deadline_us < current) ? deadline_us : current;
}

int64_t network_sm_next_deadline(const network_sm_t *sm)
{
    int64_t next = INT64_MAX;
    next = earlier(next, sm->retry_at_us);
    next = earlier(next, sm->wifi == NETWORK_WIFI_CONNECTING ? sm->connect_until_us : 0);
    next = earlier(next, sm->reconfig_pending ? sm->reconfig_until_us : 0);
    next = earlier(next, sm->service_until_us);
    next = earlier(next, sm->linger_until_us);
    return next;
}

uint32_t network_sm_service_remaining_s(const network_sm_t *sm, int64_t now_us)
{
    return network_remaining_s(sm->service_until_us, now_us);
}

uint32_t network_sm_retry_in_ms(const network_sm_t *sm, int64_t now_us)
{
    if (sm->retry_at_us == 0 || sm->retry_at_us <= now_us) {
        return 0;
    }
    return (uint32_t)((sm->retry_at_us - now_us + US_PER_MS - 1) / US_PER_MS);
}
