/*
 * Connection state machine of the network component (form tests: test_network_form.c).
 * QEMU has no Wi-Fi: nothing here calls esp_wifi or network_start(); the state machine gets a
 * simulated clock in microseconds.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "network_sm.h"
#include "unity.h"

#define S(x)  ((int64_t)(x) * 1000000LL)
#define MS(x) ((int64_t)(x) * 1000LL)

/* Unity's 64-bit asserts are disabled in this build. */
static void assert_us(int64_t expected, int64_t actual, int line)
{
    char msg[80];
    snprintf(msg, sizeof(msg), "expected %lld us, got %lld us", (long long)expected, (long long)actual);
    UNITY_TEST_ASSERT(expected == actual, line, msg);
}
#define TEST_ASSERT_EQUAL_US(expected, actual) assert_us((expected), (actual), __LINE__)

/* A configured station connected at t = 1 s. */
static void connected_sm(network_sm_t *sm)
{
    network_sm_init(sm, true, 0);
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_CONNECT, network_sm_sta_started(sm, 0));
    network_sm_got_ip(sm, S(1));
    TEST_ASSERT_EQUAL(NETWORK_WIFI_CONNECTED, sm->wifi);
}

/* ---- Back-off and the connection state machine ---- */

TEST_CASE("network: back-off doubles from 1 s up to 60 s", "[network]")
{
    const uint32_t expected[] = {1000, 2000, 4000, 8000, 16000, 32000, 60000, 60000};
    uint32_t d = network_backoff_next(0);
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        TEST_ASSERT_EQUAL_UINT32(expected[i], d);
        d = network_backoff_next(d);
    }
    TEST_ASSERT_EQUAL_UINT32(60000, network_backoff_next(45000));
    TEST_ASSERT_EQUAL_UINT32(60000, network_backoff_next(UINT32_MAX));
}

TEST_CASE("network: failed attempts retry with growing delay, success resets it", "[network]")
{
    const uint32_t expected[] = {1000, 2000, 4000, 8000, 16000, 32000, 60000, 60000, 60000};
    network_sm_t sm;
    int64_t t = 0;
    network_sm_init(&sm, true, t);
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_CONNECT, network_sm_sta_started(&sm, t));
    for (size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++) {
        t += MS(500);
        TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_NONE, network_sm_disconnected(&sm, t));
        TEST_ASSERT_EQUAL(NETWORK_WIFI_RETRYING, sm.wifi);
        TEST_ASSERT_EQUAL_UINT32(expected[i], sm.retry_delay_ms);
        TEST_ASSERT_EQUAL_UINT32(expected[i], network_sm_retry_in_ms(&sm, t));
        TEST_ASSERT_EQUAL_US(t + MS(expected[i]), network_sm_next_deadline(&sm));
        TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_NONE, network_sm_tick(&sm, t + MS(expected[i]) - 1));
        t += MS(expected[i]);
        TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_CONNECT, network_sm_tick(&sm, t));
        TEST_ASSERT_EQUAL(NETWORK_WIFI_CONNECTING, sm.wifi);
        TEST_ASSERT_TRUE(sm.configured); /* credentials are never forgotten */
        TEST_ASSERT_FALSE(network_sm_ap_wanted(&sm, t));
    }
    network_sm_got_ip(&sm, t);
    TEST_ASSERT_EQUAL(NETWORK_WIFI_CONNECTED, sm.wifi);
    TEST_ASSERT_EQUAL_UINT32(0, sm.reconnects); /* the first connection is no reconnection */
    TEST_ASSERT_EQUAL_UINT32(0, network_sm_retry_in_ms(&sm, t));

    network_sm_disconnected(&sm, t);
    TEST_ASSERT_EQUAL_UINT32(1000, sm.retry_delay_ms);
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_CONNECT, network_sm_tick(&sm, t + S(1)));
    network_sm_got_ip(&sm, t + S(2));
    TEST_ASSERT_EQUAL_UINT32(1, sm.reconnects);
    network_sm_got_ip(&sm, t + S(3)); /* address renewal: no new connection */
    TEST_ASSERT_EQUAL_UINT32(1, sm.reconnects);
}

TEST_CASE("network: duplicate disconnect events do not advance the back-off", "[network]")
{
    network_sm_t sm;
    connected_sm(&sm);
    network_sm_disconnected(&sm, S(10));
    network_sm_disconnected(&sm, S(10) + MS(200));
    TEST_ASSERT_EQUAL_UINT32(1000, sm.retry_delay_ms);
    TEST_ASSERT_EQUAL_US(S(11), network_sm_next_deadline(&sm));
}

TEST_CASE("network: a stuck attempt is abandoned after the connect timeout", "[network]")
{
    network_sm_t sm;
    network_sm_init(&sm, true, 0);
    network_sm_sta_started(&sm, 0);
    TEST_ASSERT_EQUAL_US(MS(NETWORK_CONNECT_TIMEOUT_MS), network_sm_next_deadline(&sm));
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_NONE, network_sm_tick(&sm, MS(NETWORK_CONNECT_TIMEOUT_MS) - 1));
    int64_t t = MS(NETWORK_CONNECT_TIMEOUT_MS);
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_DISCONNECT, network_sm_tick(&sm, t));
    TEST_ASSERT_EQUAL(NETWORK_WIFI_RETRYING, sm.wifi);
    TEST_ASSERT_EQUAL_UINT32(1000, sm.retry_delay_ms);
    /* the disconnect event caused by the abandon is a duplicate */
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_NONE, network_sm_disconnected(&sm, t + MS(5)));
    TEST_ASSERT_EQUAL_UINT32(1000, sm.retry_delay_ms);
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_CONNECT, network_sm_tick(&sm, t + S(1)));

    /* associated but no address (lost IP) is also bounded */
    network_sm_got_ip(&sm, t + S(2));
    network_sm_lost_ip(&sm, t + S(3));
    TEST_ASSERT_EQUAL(NETWORK_WIFI_CONNECTING, sm.wifi);
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_DISCONNECT,
                           network_sm_tick(&sm, t + S(3) + MS(NETWORK_CONNECT_TIMEOUT_MS)));
}

TEST_CASE("network: a connect call that fails schedules a retry", "[network]")
{
    network_sm_t sm;
    network_sm_init(&sm, true, 0);
    network_sm_sta_started(&sm, 0);
    network_sm_connect_failed(&sm, S(1));
    TEST_ASSERT_EQUAL(NETWORK_WIFI_RETRYING, sm.wifi);
    TEST_ASSERT_EQUAL_US(S(2), sm.retry_at_us);
    network_sm_t unconfigured;
    network_sm_init(&unconfigured, false, 0);
    network_sm_connect_failed(&unconfigured, S(1));
    TEST_ASSERT_EQUAL(NETWORK_WIFI_UNCONFIGURED, unconfigured.wifi);
}

TEST_CASE("network: unconfigured device keeps only the setup access point", "[network]")
{
    network_sm_t sm;
    network_sm_init(&sm, false, 0);
    TEST_ASSERT_EQUAL(NETWORK_WIFI_UNCONFIGURED, sm.wifi);
    TEST_ASSERT_TRUE(network_sm_ap_wanted(&sm, 0));
    TEST_ASSERT_TRUE(network_sm_ap_wanted(&sm, S(100000)));
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_NONE, network_sm_sta_started(&sm, 0));
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_NONE, network_sm_disconnected(&sm, S(1)));
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_NONE, network_sm_tick(&sm, S(1000)));
    TEST_ASSERT_EQUAL_US(INT64_MAX, network_sm_next_deadline(&sm));
    TEST_ASSERT_EQUAL(NETWORK_WIFI_UNCONFIGURED, sm.wifi);
}

TEST_CASE("network: access point decision", "[network]")
{
    for (int i = 0; i < 8; i++) {
        bool fresh = i & 1, service = i & 2, linger = i & 4;
        TEST_ASSERT_TRUE(network_ap_wanted(false, fresh, service, linger)); /* unconfigured */
    }
    TEST_ASSERT_FALSE(network_ap_wanted(true, false, false, false)); /* connected or retrying */
    TEST_ASSERT_TRUE(network_ap_wanted(true, true, false, false));   /* fresh, not connected */
    TEST_ASSERT_TRUE(network_ap_wanted(true, false, true, false));   /* service mode */
    TEST_ASSERT_TRUE(network_ap_wanted(true, false, false, true));    /* linger */
}

TEST_CASE("network: credentials saved on the setup AP, then the first connection", "[network]")
{
    network_sm_t sm;
    network_sm_init(&sm, false, 0);
    /* the station is not running yet: load the config, its start event connects */
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_LOAD_STA, network_sm_credentials_saved(&sm, false, S(5)));
    TEST_ASSERT_TRUE(sm.configured);
    TEST_ASSERT_TRUE(sm.fresh);
    TEST_ASSERT_TRUE(network_sm_ap_wanted(&sm, S(5)));
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_CONNECT, network_sm_sta_started(&sm, S(5)));
    /* wrong password: the access point stays so the credentials can be corrected */
    int64_t t = S(10);
    for (int i = 0; i < 10; i++) {
        network_sm_disconnected(&sm, t);
        TEST_ASSERT_TRUE(network_sm_ap_wanted(&sm, t));
        t = sm.retry_at_us;
        TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_CONNECT, network_sm_tick(&sm, t));
    }
    network_sm_got_ip(&sm, t);
    TEST_ASSERT_FALSE(sm.fresh);
    TEST_ASSERT_TRUE(network_sm_ap_wanted(&sm, t + S(NETWORK_AP_LINGER_S) - 1));
    TEST_ASSERT_EQUAL_US(t + S(NETWORK_AP_LINGER_S), network_sm_next_deadline(&sm));
    network_sm_tick(&sm, t + S(NETWORK_AP_LINGER_S));
    TEST_ASSERT_FALSE(network_sm_ap_wanted(&sm, t + S(NETWORK_AP_LINGER_S)));
    TEST_ASSERT_EQUAL_US(INT64_MAX, network_sm_next_deadline(&sm));
    /* a later disconnect does not reopen the access point */
    network_sm_disconnected(&sm, t + S(500));
    TEST_ASSERT_FALSE(network_sm_ap_wanted(&sm, t + S(500)));
}

TEST_CASE("network: new credentials while connected wait for the old link to drop", "[network]")
{
    network_sm_t sm;
    connected_sm(&sm);
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_DISCONNECT, network_sm_credentials_saved(&sm, true, S(20)));
    TEST_ASSERT_TRUE(sm.reconfig_pending);
    TEST_ASSERT_TRUE(network_sm_ap_wanted(&sm, S(20)));
    /* an address of the old network does not count as success of the new credentials */
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_NONE, network_sm_got_ip(&sm, S(20) + MS(10)));
    TEST_ASSERT_TRUE(sm.fresh);
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_NONE, network_sm_sta_started(&sm, S(20) + MS(20)));
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_LOAD_STA | NETWORK_ACT_CONNECT,
                           network_sm_disconnected(&sm, S(20) + MS(50)));
    TEST_ASSERT_FALSE(sm.reconfig_pending);
    TEST_ASSERT_EQUAL(NETWORK_WIFI_CONNECTING, sm.wifi);
    network_sm_got_ip(&sm, S(25));
    TEST_ASSERT_EQUAL(NETWORK_WIFI_CONNECTED, sm.wifi);
    TEST_ASSERT_EQUAL_UINT32(1, sm.reconnects);
    TEST_ASSERT_FALSE(sm.fresh);
}

TEST_CASE("network: new credentials apply after the reconfiguration timeout", "[network]")
{
    network_sm_t sm;
    connected_sm(&sm);
    network_sm_credentials_saved(&sm, true, S(20));
    int64_t due = S(20) + MS(NETWORK_RECONFIG_TIMEOUT_MS);
    TEST_ASSERT_EQUAL_US(due, network_sm_next_deadline(&sm));
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_NONE, network_sm_tick(&sm, due - 1));
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_LOAD_STA | NETWORK_ACT_CONNECT, network_sm_tick(&sm, due));
    TEST_ASSERT_FALSE(sm.reconfig_pending);
}

TEST_CASE("network: new credentials while retrying apply at once with a fresh back-off", "[network]")
{
    network_sm_t sm;
    network_sm_init(&sm, true, 0);
    network_sm_sta_started(&sm, 0);
    int64_t t = 0;
    for (int i = 0; i < 4; i++) { /* back-off grows to 16 s */
        network_sm_disconnected(&sm, t);
        t = sm.retry_at_us;
        network_sm_tick(&sm, t);
    }
    network_sm_disconnected(&sm, t);
    TEST_ASSERT_EQUAL_UINT32(16000, sm.retry_delay_ms);
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_LOAD_STA | NETWORK_ACT_CONNECT,
                           network_sm_credentials_saved(&sm, true, t + S(1)));
    TEST_ASSERT_EQUAL_US(0, sm.retry_at_us);
    TEST_ASSERT_EQUAL(NETWORK_WIFI_CONNECTING, sm.wifi);
    network_sm_disconnected(&sm, t + S(2));
    TEST_ASSERT_EQUAL_UINT32(1000, sm.retry_delay_ms);
    TEST_ASSERT_TRUE(network_sm_ap_wanted(&sm, t + S(2)));
}

TEST_CASE("network: service mode opens the AP for 10 minutes and restarts", "[network]")
{
    network_sm_t sm;
    connected_sm(&sm);
    TEST_ASSERT_FALSE(network_sm_ap_wanted(&sm, S(5)));
    TEST_ASSERT_EQUAL_UINT32(0, network_sm_service_remaining_s(&sm, S(5)));
    network_sm_enter_service(&sm, S(5));
    TEST_ASSERT_TRUE(network_sm_ap_wanted(&sm, S(5)));
    TEST_ASSERT_EQUAL_UINT32(NETWORK_SERVICE_MINUTES * 60, network_sm_service_remaining_s(&sm, S(5)));
    TEST_ASSERT_EQUAL_UINT32(1, network_sm_service_remaining_s(&sm, S(5) + S(599) + MS(500)));
    /* holding the button again restarts the full period */
    network_sm_enter_service(&sm, S(305));
    int64_t end = S(305) + S(NETWORK_SERVICE_MINUTES * 60);
    TEST_ASSERT_EQUAL_US(end, network_sm_next_deadline(&sm));
    TEST_ASSERT_EQUAL_UINT(NETWORK_ACT_NONE, network_sm_tick(&sm, end - 1));
    TEST_ASSERT_TRUE(network_sm_ap_wanted(&sm, end - 1));
    network_sm_tick(&sm, end);
    TEST_ASSERT_FALSE(network_sm_ap_wanted(&sm, end));
    TEST_ASSERT_EQUAL_UINT32(0, network_sm_service_remaining_s(&sm, end));
    TEST_ASSERT_EQUAL_US(INT64_MAX, network_sm_next_deadline(&sm));
    TEST_ASSERT_EQUAL(NETWORK_WIFI_CONNECTED, sm.wifi); /* the station is untouched */
    TEST_ASSERT_TRUE(sm.configured);
}

TEST_CASE("network: service mode ends but an unconfigured AP stays", "[network]")
{
    network_sm_t sm;
    network_sm_init(&sm, false, 0);
    network_sm_enter_service(&sm, S(1));
    network_sm_tick(&sm, S(1) + S(NETWORK_SERVICE_MINUTES * 60));
    TEST_ASSERT_EQUAL_UINT32(0, network_sm_service_remaining_s(&sm, S(1) + S(NETWORK_SERVICE_MINUTES * 60)));
    TEST_ASSERT_TRUE(network_sm_ap_wanted(&sm, S(2000)));
}

TEST_CASE("network: deadlines and remaining time round correctly", "[network]")
{
    TEST_ASSERT_EQUAL_UINT32(0, network_remaining_s(0, 5));
    TEST_ASSERT_EQUAL_UINT32(0, network_remaining_s(S(10), S(10)));
    TEST_ASSERT_EQUAL_UINT32(0, network_remaining_s(S(10), S(11)));
    TEST_ASSERT_EQUAL_UINT32(1, network_remaining_s(S(10), S(10) - 1));
    TEST_ASSERT_EQUAL_UINT32(1, network_remaining_s(S(10), S(9)));
    TEST_ASSERT_EQUAL_UINT32(2, network_remaining_s(S(10), S(9) - 1));

    network_sm_t sm;
    connected_sm(&sm);
    network_sm_enter_service(&sm, S(2));
    network_sm_disconnected(&sm, S(3));
    TEST_ASSERT_EQUAL_US(S(4), network_sm_next_deadline(&sm)); /* retry before service end */
    TEST_ASSERT_EQUAL_UINT32(1, network_sm_retry_in_ms(&sm, S(4) - 1));
    TEST_ASSERT_EQUAL_UINT32(0, network_sm_retry_in_ms(&sm, S(4)));
}
