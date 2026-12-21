/*
 * REST API v1 core: POST /play, POST /stop, PATCH /settings and GET /status against the fake
 * firmware of test_web.c.
 */
#include <string.h>
#include "test_web_fake.h"
#include "unity.h"

/* ---- POST /play ---- */

TEST_CASE("web: play rejects invalid bodies without queuing", "[web]")
{
    char deep[300] = "{\"id\":";
    size_t n = strlen(deep);
    memset(deep + n, '[', 120);
    memset(deep + n + 120, ']', 120);
    strcpy(deep + n + 240, "}");
    char big[WEB_JSON_BODY_MAX + 2];
    memset(big, ' ', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    memcpy(big, "{\"id\":\"tiket\"}", 14); /* 513 bytes: valid JSON but too large */

    const struct { const char *body, *code; } cases[] = {
        {"{\"id\":\"tiket\",\"category\":\"office\"}", "invalid_request"},
        {"{}", "invalid_request"},
        {"{\"priority\":\"high\"}", "invalid_request"},
        {"{\"id\":5}", "invalid_type"},
        {"{\"id\":null}", "invalid_type"},
        {"{\"category\":true}", "invalid_type"},
        {"{\"id\":\"tiket\",\"priority\":1}", "invalid_type"},
        {"{\"id\":\"tiket\",\"extra\":1}", "unknown_field"},
        {"{\"id\":\"tiket\",\"id\":\"patek\"}", "duplicate_field"},
        {"{\"id\":\"tiket\",\"priority\":\"urgent\"}", "invalid_priority"},
        {"{\"id\":\"tiket\",\"priority\":\"HIGH\"}", "invalid_priority"},
        {"{\"id\":\"../etc/passwd\"}", "invalid_id"},
        {"{\"id\":\"%2e%2e\"}", "invalid_id"},
        {"{\"id\":\"Tiket\"}", "invalid_id"},
        {"{\"id\":\"\"}", "invalid_id"},
        {"{\"id\":\"a234567890123456789012345678901234567890123456789\"}", "invalid_id"},
        {"{\"category\":\"Office\"}", "invalid_category"},
        {"{\"category\":\"\"}", "invalid_category"},
        {"[\"tiket\"]", "invalid_json"},
        {"\"tiket\"", "invalid_json"},
        {"{\"id\":\"tiket\"} x", "invalid_json"},
        {"{\"id\":", "invalid_json"},
        {"", "invalid_json"},
        {deep, "invalid_json"},
        {big, "body_too_large"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        tw_reset();
        TEST_ASSERT_EQUAL_MESSAGE(400, tw_call(WEB_METHOD_POST, "/api/v1/play", TW_AUTH_PLAYER, cases[i].body),
                                  cases[i].body);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(cases[i].code, tw_error(), cases[i].body);
        TEST_ASSERT_EQUAL(0, tw.play_calls);
    }
    TEST_ASSERT_EQUAL(0, tw_recv_calls()); /* an oversize body is refused before it is read */
    tw_reset();
    EXPECT(400, "invalid_json", tw_call(WEB_METHOD_POST, "/api/v1/play", TW_AUTH_PLAYER, NULL));
}

TEST_CASE("web: play queues by id or category with a priority", "[web]")
{
    tw_reset();
    TEST_ASSERT_EQUAL(202, tw_call(WEB_METHOD_POST, "/api/v1/play", TW_AUTH_PLAYER, "{\"id\":\"tiket\"}"));
    TEST_ASSERT_FALSE(tw.played_category);
    TEST_ASSERT_EQUAL_STRING("tiket", tw.played);
    TEST_ASSERT_EQUAL(PLAYER_PRIORITY_NORMAL, tw.priority);
    TEST_ASSERT_EQUAL(42, cJSON_GetObjectItem(tw_json, "request_id")->valueint);
    TEST_ASSERT_EQUAL_STRING("tiket", cJSON_GetObjectItem(tw_json, "id")->valuestring);
    TEST_ASSERT_EQUAL_STRING("queued", cJSON_GetObjectItem(tw_json, "state")->valuestring);

    tw.next_play = (player_result_t){.status = PLAYER_QUEUED, .request_id = 43, .id = "lokalne"};
    TEST_ASSERT_EQUAL(202, tw_call(WEB_METHOD_POST, "/api/v1/play", TW_AUTH_PLAYER,
                                   " {\"priority\":\"high\", \"category\":\"dev\"}\r\n"));
    TEST_ASSERT_TRUE(tw.played_category);
    TEST_ASSERT_EQUAL_STRING("dev", tw.played);
    TEST_ASSERT_EQUAL(PLAYER_PRIORITY_HIGH, tw.priority);
    TEST_ASSERT_EQUAL_STRING("lokalne", cJSON_GetObjectItem(tw_json, "id")->valuestring);

    TEST_ASSERT_EQUAL(202, tw_call(WEB_METHOD_POST, "/api/v1/play", TW_AUTH_PLAYER,
                                   "{\"id\":\"tiket\",\"priority\":\"low\"}"));
    TEST_ASSERT_EQUAL(PLAYER_PRIORITY_LOW, tw.priority);

    char exact[WEB_JSON_BODY_MAX + 1]; /* exactly at the limit */
    memset(exact, ' ', WEB_JSON_BODY_MAX);
    exact[WEB_JSON_BODY_MAX] = '\0';
    memcpy(exact, "{\"id\":\"tiket\"}", 14);
    TEST_ASSERT_EQUAL(202, tw_call(WEB_METHOD_POST, "/api/v1/play", TW_AUTH_PLAYER, exact));
    TEST_ASSERT_EQUAL(4, tw.play_calls);
}

TEST_CASE("web: play maps every player status", "[web]")
{
    static const struct { player_status_t status; int http; const char *code; } cases[] = {
        {PLAYER_ERR_NOT_FOUND, 404, "not_found"},     {PLAYER_ERR_MUTED, 409, "muted"},
        {PLAYER_ERR_DUPLICATE, 429, "duplicate"},     {PLAYER_ERR_QUEUE_FULL, 429, "queue_full"},
        {PLAYER_ERR_MAINTENANCE, 503, "maintenance"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        tw_reset();
        tw.next_play = (player_result_t){.status = cases[i].status};
        EXPECT(cases[i].http, cases[i].code, tw_call(WEB_METHOD_POST, "/api/v1/play", TW_AUTH_PLAYER, "{\"id\":\"tiket\"}"));
        TEST_ASSERT_EQUAL(0, tw_resp.retry_after_s);
    }
    static const struct { uint32_t ms, s; } cooldown[] = {{6400, 7}, {1000, 1}, {1001, 2}, {1, 1}, {0, 1}, {10000, 10}};
    for (size_t i = 0; i < sizeof(cooldown) / sizeof(cooldown[0]); i++) {
        tw_reset();
        tw.next_play = (player_result_t){.status = PLAYER_ERR_COOLDOWN, .retry_after_ms = cooldown[i].ms};
        EXPECT(429, "cooldown", tw_call(WEB_METHOD_POST, "/api/v1/play", TW_AUTH_PLAYER, "{\"category\":\"dev\"}"));
        TEST_ASSERT_EQUAL_UINT32(cooldown[i].ms, (uint32_t)cJSON_GetObjectItem(tw_json, "retry_after_ms")->valuedouble);
        TEST_ASSERT_EQUAL_UINT32(cooldown[i].s, tw_resp.retry_after_s);
    }
}

/* The client sends part of the announced body, then closes. */
static int cut_recv(void *ctx, char *buf, size_t len)
{
    int *calls = ctx;
    if ((*calls)++ > 0) {
        return 0;
    }
    static const char part[] = "{\"id\":\"tik";
    size_t n = sizeof(part) - 1 < len ? sizeof(part) - 1 : len;
    memcpy(buf, part, n);
    return (int)n;
}

TEST_CASE("web: stop answers at once and a cut body closes the connection", "[web]")
{
    tw_reset();
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_POST, "/api/v1/stop", TW_AUTH_PLAYER, NULL));
    TEST_ASSERT_EQUAL(1, tw.stop_calls);
    TEST_ASSERT_EQUAL_STRING("stopped", cJSON_GetObjectItem(tw_json, "state")->valuestring);

    int calls = 0;
    web_request_t req = {.method = WEB_METHOD_POST, .uri = "/api/v1/play", .authorization = TW_AUTH_PLAYER,
                         .content_length = 14, .recv = cut_recv, .recv_ctx = &calls};
    EXPECT(400, "body_incomplete", tw_run(&req));
    TEST_ASSERT_TRUE(tw_resp.close_connection);
    TEST_ASSERT_EQUAL(0, tw.play_calls);
}

/* ---- PATCH /settings ---- */

static const cJSON *item(const cJSON *obj, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    TEST_ASSERT_NOT_NULL_MESSAGE(v, key);
    return v;
}

TEST_CASE("web: settings rejects invalid changes without applying any", "[web]")
{
    static const struct { const char *auth, *body; int http; const char *code; } cases[] = {
        {TW_AUTH_PLAYER, "{\"volume\":101}", 400, "invalid_volume"},
        {TW_AUTH_PLAYER, "{\"volume\":-1}", 400, "invalid_volume"},
        {TW_AUTH_PLAYER, "{\"volume\":30.5}", 400, "invalid_volume"},
        {TW_AUTH_PLAYER, "{\"volume\":\"30\"}", 400, "invalid_type"},
        {TW_AUTH_PLAYER, "{\"volume\":null}", 400, "invalid_type"},
        {TW_AUTH_PLAYER, "{\"muted\":1}", 400, "invalid_type"},
        {TW_AUTH_PLAYER, "{\"volume\":30,\"muted\":\"true\"}", 400, "invalid_type"},
        {TW_AUTH_ADMIN, "{\"bt_keyboard_enabled\":\"yes\"}", 400, "invalid_type"},
        {TW_AUTH_PLAYER, "{}", 400, "invalid_request"},
        {TW_AUTH_PLAYER, "{\"volume\":30,\"color\":\"red\"}", 400, "unknown_field"},
        {TW_AUTH_PLAYER, "{\"volume\":30,\"volume\":40}", 400, "duplicate_field"},
        {TW_AUTH_PLAYER, "[30]", 400, "invalid_json"},
        {TW_AUTH_PLAYER, "{\"volume\":30,\"bt_keyboard_enabled\":true}", 403, "forbidden"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        tw_reset();
        TEST_ASSERT_EQUAL_MESSAGE(cases[i].http, tw_call(WEB_METHOD_PATCH, "/api/v1/settings", cases[i].auth,
                                                         cases[i].body), cases[i].body);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(cases[i].code, tw_error(), cases[i].body);
        TEST_ASSERT_EQUAL(0, tw.save_calls + tw.set_volume_calls + tw.set_muted_calls);
    }
    tw_reset();
    tw_call(WEB_METHOD_PATCH, "/api/v1/settings", TW_AUTH_PLAYER, "{\"volume\":30,\"color\":\"red\"}");
    TEST_ASSERT_EQUAL_STRING("color", item(tw_json, "field")->valuestring);
}

TEST_CASE("web: settings change only the given fields and save once", "[web]")
{
    tw_reset();
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_PATCH, "/api/v1/settings", TW_AUTH_PLAYER,
                                   "{\"volume\":30,\"muted\":true}"));
    TEST_ASSERT_EQUAL(1, tw.save_calls);
    TEST_ASSERT_EQUAL(30, tw.volume);
    TEST_ASSERT_TRUE(tw.muted);
    TEST_ASSERT_EQUAL(30, tw.stored.volume_pct);
    TEST_ASSERT_TRUE(tw.stored.muted);
    TEST_ASSERT_EQUAL(30, item(tw_json, "volume")->valueint);
    TEST_ASSERT_TRUE(cJSON_IsTrue(item(tw_json, "muted")));
    TEST_ASSERT_TRUE(cJSON_IsFalse(item(tw_json, "bt_keyboard_enabled")));

    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_PATCH, "/api/v1/settings", TW_AUTH_PLAYER, "{\"muted\":false}"));
    TEST_ASSERT_EQUAL(2, tw.save_calls);
    TEST_ASSERT_EQUAL(1, tw.set_volume_calls); /* the volume was not part of the change */
    TEST_ASSERT_EQUAL(30, tw.stored.volume_pct);
    TEST_ASSERT_FALSE(tw.stored.muted);

    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_PATCH, "/api/v1/settings", TW_AUTH_ADMIN,
                                   "{\"bt_keyboard_enabled\":true,\"volume\":0}"));
    TEST_ASSERT_EQUAL(3, tw.save_calls);
    TEST_ASSERT_TRUE(tw.stored.bt_keyboard_enabled);
    TEST_ASSERT_EQUAL(0, tw.stored.volume_pct);
    TEST_ASSERT_TRUE(cJSON_IsTrue(item(tw_json, "bt_keyboard_enabled")));

    /* mute works even when flash fails, and the client hears about the failure */
    tw_reset();
    tw.save_err = ESP_FAIL;
    EXPECT(500, "storage_error", tw_call(WEB_METHOD_PATCH, "/api/v1/settings", TW_AUTH_PLAYER, "{\"muted\":true}"));
    TEST_ASSERT_TRUE(tw.muted);
    TEST_ASSERT_EQUAL(1, tw.save_calls);

    /* settings that cannot be loaded start from the running state */
    tw_reset();
    tw.load_err = ESP_ERR_NOT_FOUND;
    tw.stored.volume_pct = 99;
    tw.volume = 40;
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_PATCH, "/api/v1/settings", TW_AUTH_PLAYER, "{\"muted\":true}"));
    TEST_ASSERT_EQUAL(40, tw.stored.volume_pct);
}

/* ---- GET /status ---- */

TEST_CASE("web: status has the documented shape", "[web]")
{
    tw_reset();
    tw.playing = true;
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_GET, "/api/v1/status", TW_AUTH_PLAYER, NULL));
    TEST_ASSERT_EQUAL(12, cJSON_GetArraySize(tw_json));
    TEST_ASSERT_EQUAL_STRING("test-1.0", item(tw_json, "version")->valuestring);
    TEST_ASSERT_EQUAL_STRING("player", item(tw_json, "role")->valuestring);
    const cJSON *p = item(tw_json, "player");
    TEST_ASSERT_EQUAL_STRING("playing", item(p, "state")->valuestring);
    TEST_ASSERT_EQUAL_STRING("tiket", item(p, "id")->valuestring);
    TEST_ASSERT_EQUAL(42, item(p, "request_id")->valueint);
    TEST_ASSERT_EQUAL(2, item(p, "queue")->valueint);
    TEST_ASSERT_EQUAL(25, item(tw_json, "volume")->valueint);
    TEST_ASSERT_TRUE(cJSON_IsFalse(item(tw_json, "muted")));
    const cJSON *st = item(tw_json, "storage");
    TEST_ASSERT_TRUE(cJSON_IsTrue(item(st, "available")));
    TEST_ASSERT_EQUAL(983040, item(st, "total_bytes")->valueint);
    TEST_ASSERT_EQUAL(24576, item(st, "used_bytes")->valueint);
    TEST_ASSERT_EQUAL(2, item(st, "sounds")->valueint);
    const cJSON *h = item(tw_json, "heap");
    TEST_ASSERT_EQUAL(100000, item(h, "free")->valueint);
    TEST_ASSERT_EQUAL(80000, item(h, "min")->valueint);
    TEST_ASSERT_EQUAL(60000, item(h, "largest")->valueint);
    const cJSON *w = item(tw_json, "wifi");
    TEST_ASSERT_EQUAL_STRING("connected", item(w, "state")->valuestring);
    TEST_ASSERT_EQUAL_STRING("office", item(w, "ssid")->valuestring);
    TEST_ASSERT_EQUAL_STRING("192.168.1.50", item(w, "ip")->valuestring);
    TEST_ASSERT_EQUAL(-60, item(w, "rssi")->valueint);
    TEST_ASSERT_TRUE(cJSON_IsFalse(item(w, "ap_active")));
    TEST_ASSERT_EQUAL(0, item(w, "service_remaining_s")->valueint);
    TEST_ASSERT_EQUAL_STRING("unavailable", item(tw_json, "bluetooth")->valuestring);
    const cJSON *fw = item(tw_json, "firmware");
    TEST_ASSERT_TRUE(cJSON_IsFalse(item(fw, "updates")));
    TEST_ASSERT_EQUAL_STRING("ota_0", item(fw, "partition")->valuestring);
    TEST_ASSERT_TRUE(cJSON_IsFalse(item(fw, "pending_verify")));
    TEST_ASSERT_TRUE(cJSON_IsNull(item(fw, "rolled_back")));
    const cJSON *a = item(tw_json, "audio");
    TEST_ASSERT_EQUAL(3, item(a, "underruns")->valueint);
    TEST_ASSERT_EQUAL(1, item(a, "failed")->valueint);
    TEST_ASSERT_EQUAL(123, item(tw_json, "uptime_s")->valueint);

    /* idle, Wi-Fi lost with the service access point open, sounds unavailable */
    tw_reset();
    tw.available = false;
    tw.muted = true;
    tw.net = (network_status_t){.wifi = NETWORK_WIFI_RETRYING, .ssid = "office", .ip = "10.0.0.9", .rssi = -70,
                                .ap_active = true, .service_remaining_s = 540};
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_GET, "/api/v1/status", TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_EQUAL_STRING("admin", item(tw_json, "role")->valuestring); /* tells the web UI to show admin tools */
    p = item(tw_json, "player");
    TEST_ASSERT_EQUAL_STRING("idle", item(p, "state")->valuestring);
    TEST_ASSERT_TRUE(cJSON_IsNull(item(p, "id")));
    TEST_ASSERT_TRUE(cJSON_IsTrue(item(tw_json, "muted")));
    st = item(tw_json, "storage");
    TEST_ASSERT_TRUE(cJSON_IsFalse(item(st, "available")));
    TEST_ASSERT_EQUAL(0, item(st, "sounds")->valueint);
    TEST_ASSERT_EQUAL(0, item(st, "total_bytes")->valueint);
    w = item(tw_json, "wifi");
    TEST_ASSERT_EQUAL_STRING("retrying", item(w, "state")->valuestring);
    TEST_ASSERT_TRUE(cJSON_IsNull(item(w, "ip")));
    TEST_ASSERT_TRUE(cJSON_IsNull(item(w, "rssi")));
    TEST_ASSERT_TRUE(cJSON_IsTrue(item(w, "ap_active")));
    TEST_ASSERT_EQUAL(540, item(w, "service_remaining_s")->valueint);

    tw.net = (network_status_t){.wifi = NETWORK_WIFI_UNCONFIGURED, .ap_active = true};
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_GET, "/api/v1/status", TW_AUTH_ADMIN, NULL));
    w = item(tw_json, "wifi");
    TEST_ASSERT_EQUAL_STRING("unconfigured", item(w, "state")->valuestring);
    TEST_ASSERT_TRUE(cJSON_IsNull(item(w, "ssid")));
}
