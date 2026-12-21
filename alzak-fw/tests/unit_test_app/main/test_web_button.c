/*
 * GET /button and PATCH /button/bindings (components/web/web_api_button.c) against the fake
 * firmware: admin only, the state without the button's address, missing sounds, partial changes,
 * validation of every binding before anything is saved, and the error answers.
 */
#include <string.h>
#include "test_web_fake.h"
#include "unity.h"

#define BUTTON_URI   "/api/v1/button"
#define BINDINGS_URI "/api/v1/button/bindings"

/* ---- fake button (part of tw_backend in test_web.c) ---- */

void tw_button_reset(void)
{
    tw.button_available = true;
    tw.button = (bt_button_info_t){
        .listening = true, .bound = true, .seen = true, .last_seen_s = 5, .rssi = -40,
        .has_battery = true, .battery_pct = 90, .presses = 3, .mac = {1, 2, 3, 4, 5, 6},
    };
    memset(tw.button_map, 0, sizeof(tw.button_map));
    tw.button_map[STORAGE_BTN_PRESS] = (storage_btn_binding_t){.action = STORAGE_BTN_ACTION_RANDOM, .arg = ""};
    tw.button_map[STORAGE_BTN_DOUBLE] = (storage_btn_binding_t){.action = STORAGE_BTN_ACTION_PLAY, .arg = "tiket"};
    tw.button_map[STORAGE_BTN_TRIPLE] = (storage_btn_binding_t){.action = STORAGE_BTN_ACTION_PLAY, .arg = "gone"};
    tw.button_map[STORAGE_BTN_LONG] = (storage_btn_binding_t){.action = STORAGE_BTN_ACTION_NONE};
}

bool tw_fake_button_available(void) { return tw.button_available; }
void tw_fake_button_info(bt_button_info_t *out) { *out = tw.button; }

void tw_fake_button_map_get(storage_btn_binding_t out[STORAGE_BTN_EVENTS])
{
    memcpy(out, tw.button_map, sizeof(tw.button_map));
}

esp_err_t tw_fake_button_map_set(const storage_btn_binding_t map[STORAGE_BTN_EVENTS])
{
    tw.button_set_calls++;
    if (tw.button_set_err == ESP_OK) {
        memcpy(tw.button_map, map, sizeof(tw.button_map));
    }
    return tw.button_set_err;
}

/* ---- helpers ---- */

static const cJSON *binding(const char *event)
{
    const cJSON *b = cJSON_GetObjectItem(cJSON_GetObjectItem(tw_json, "bindings"), event);
    TEST_ASSERT_NOT_NULL_MESSAGE(b, event);
    return b;
}

static const char *bstr(const char *event, const char *key)
{
    const cJSON *v = cJSON_GetObjectItem(binding(event), key);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static bool btrue(const char *event, const char *key)
{
    return cJSON_IsTrue(cJSON_GetObjectItem(binding(event), key));
}

static void expect_binding(storage_btn_event_t e, storage_btn_action_t action, const char *arg)
{
    TEST_ASSERT_EQUAL(action, tw.button_map[e].action);
    TEST_ASSERT_EQUAL_STRING(arg, tw.button_map[e].arg);
}

/* ---- tests ---- */

TEST_CASE("web button: admin token only, GET and PATCH", "[web]")
{
    tw_reset();
    EXPECT(401, "unauthorized", tw_call(WEB_METHOD_GET, BUTTON_URI, NULL, NULL));
    EXPECT(403, "forbidden", tw_call(WEB_METHOD_GET, BUTTON_URI, TW_AUTH_PLAYER, NULL));
    EXPECT(403, "forbidden", tw_call(WEB_METHOD_PATCH, BINDINGS_URI, TW_AUTH_PLAYER, "{\"long\":{\"action\":\"none\"}}"));
    EXPECT(405, "method_not_allowed", tw_call(WEB_METHOD_PATCH, BUTTON_URI, TW_AUTH_ADMIN, "{}"));
    TEST_ASSERT_EQUAL_STRING("GET", tw_resp.allow);
    EXPECT(405, "method_not_allowed", tw_call(WEB_METHOD_GET, BINDINGS_URI, TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_EQUAL_STRING("PATCH", tw_resp.allow);
    TEST_ASSERT_EQUAL(0, tw.button_set_calls);
}

TEST_CASE("web button: GET shows the state and bindings, flags missing sounds, hides the address", "[web]")
{
    tw_reset();
    tw.stored.bt_keyboard_enabled = true;
    EXPECT(200, "", tw_call(WEB_METHOD_GET, BUTTON_URI, TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(tw_json, "available")));
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(tw_json, "enabled")));
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(tw_json, "listening")));
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(tw_json, "bound")));
    TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItem(tw_json, "key")));
    TEST_ASSERT_EQUAL(5, cJSON_GetObjectItem(tw_json, "last_seen_s")->valueint);
    TEST_ASSERT_EQUAL(-40, cJSON_GetObjectItem(tw_json, "rssi")->valueint);
    TEST_ASSERT_EQUAL(90, cJSON_GetObjectItem(tw_json, "battery")->valueint);
    TEST_ASSERT_EQUAL(3, cJSON_GetObjectItem(tw_json, "presses")->valueint);
    TEST_ASSERT_NULL(cJSON_GetObjectItem(tw_json, "mac"));
    TEST_ASSERT_NULL(strstr(web_response_body(&tw_resp), "01:02"));

    TEST_ASSERT_EQUAL_STRING("random", bstr("press", "action"));
    TEST_ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(binding("press"), "category")));
    TEST_ASSERT_FALSE(btrue("press", "missing"));
    TEST_ASSERT_EQUAL_STRING("play", bstr("double", "action"));
    TEST_ASSERT_EQUAL_STRING("tiket", bstr("double", "id"));
    TEST_ASSERT_EQUAL_STRING("A máš na to \"tiket\"? \\o/", bstr("double", "title"));
    TEST_ASSERT_FALSE(btrue("double", "missing"));
    TEST_ASSERT_EQUAL_STRING("gone", bstr("triple", "id"));
    TEST_ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(binding("triple"), "title")));
    TEST_ASSERT_TRUE(btrue("triple", "missing"));
    TEST_ASSERT_EQUAL_STRING("none", bstr("long", "action"));

    /* nothing heard yet: no signal, battery or time */
    tw_reset();
    tw.button.seen = false;
    EXPECT(200, "", tw_call(WEB_METHOD_GET, BUTTON_URI, TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItem(tw_json, "enabled")));
    TEST_ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(tw_json, "last_seen_s")));
    TEST_ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(tw_json, "rssi")));
    TEST_ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(tw_json, "battery")));

    /* a deleted category is missing too; without the library every sound is */
    tw_reset();
    tw.button_map[STORAGE_BTN_PRESS] = (storage_btn_binding_t){.action = STORAGE_BTN_ACTION_RANDOM, .arg = "gone"};
    EXPECT(200, "", tw_call(WEB_METHOD_GET, BUTTON_URI, TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_EQUAL_STRING("gone", bstr("press", "category"));
    TEST_ASSERT_TRUE(btrue("press", "missing"));
    tw.available = false;
    EXPECT(200, "", tw_call(WEB_METHOD_GET, BUTTON_URI, TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_TRUE(btrue("double", "missing"));
}

TEST_CASE("web button: PATCH changes only the given presses and answers the new state", "[web]")
{
    tw_reset();
    EXPECT(200, "", tw_call(WEB_METHOD_PATCH, BINDINGS_URI, TW_AUTH_ADMIN,
                            "{\"long\":{\"action\":\"play\",\"id\":\"lokalne\"},"
                            "\"press\":{\"action\":\"random\",\"category\":\"dev\"}}"));
    TEST_ASSERT_EQUAL(1, tw.button_set_calls);
    expect_binding(STORAGE_BTN_LONG, STORAGE_BTN_ACTION_PLAY, "lokalne");
    expect_binding(STORAGE_BTN_PRESS, STORAGE_BTN_ACTION_RANDOM, "dev");
    expect_binding(STORAGE_BTN_DOUBLE, STORAGE_BTN_ACTION_PLAY, "tiket");
    expect_binding(STORAGE_BTN_TRIPLE, STORAGE_BTN_ACTION_PLAY, "gone"); /* untouched, even though missing */
    TEST_ASSERT_EQUAL_STRING("Mně to lokálně funguje!", bstr("long", "title"));
    TEST_ASSERT_EQUAL_STRING("dev", bstr("press", "category"));

    EXPECT(200, "", tw_call(WEB_METHOD_PATCH, BINDINGS_URI, TW_AUTH_ADMIN,
                            "{\"press\":{\"action\":\"random\",\"category\":null},\"double\":{\"action\":\"none\"},"
                            "\"triple\":{\"action\":\"random\"}}"));
    TEST_ASSERT_EQUAL(2, tw.button_set_calls);
    expect_binding(STORAGE_BTN_PRESS, STORAGE_BTN_ACTION_RANDOM, "");
    expect_binding(STORAGE_BTN_DOUBLE, STORAGE_BTN_ACTION_NONE, "");
    expect_binding(STORAGE_BTN_TRIPLE, STORAGE_BTN_ACTION_RANDOM, "");
    expect_binding(STORAGE_BTN_LONG, STORAGE_BTN_ACTION_PLAY, "lokalne");
    TEST_ASSERT_EQUAL_STRING("none", bstr("double", "action"));
}

TEST_CASE("web button: PATCH checks every binding before saving any", "[web]")
{
    static const struct {
        int status;
        const char *code;
        const char *body;
    } bad[] = {
        {400, "invalid_request", "{}"},
        {400, "unknown_field", "{\"quadruple\":{\"action\":\"none\"}}"},
        {400, "duplicate_field", "{\"long\":{\"action\":\"none\"},\"long\":{\"action\":\"none\"}}"},
        {400, "invalid_type", "{\"press\":\"random\"}"},
        {400, "invalid_request", "{\"press\":{\"id\":\"tiket\"}}"},
        {400, "invalid_type", "{\"press\":{\"action\":5}}"},
        {400, "invalid_request", "{\"press\":{\"action\":\"jump\"}}"},
        {400, "unknown_field", "{\"press\":{\"action\":\"none\",\"color\":\"red\"}}"},
        {400, "invalid_request", "{\"press\":{\"action\":\"none\",\"id\":\"tiket\"}}"},
        {400, "invalid_request", "{\"press\":{\"action\":\"play\"}}"},
        {400, "invalid_request", "{\"press\":{\"action\":\"play\",\"id\":\"tiket\",\"category\":\"dev\"}}"},
        {400, "invalid_type", "{\"press\":{\"action\":\"play\",\"id\":7}}"},
        {400, "invalid_id", "{\"press\":{\"action\":\"play\",\"id\":\"../tiket\"}}"},
        {404, "not_found", "{\"press\":{\"action\":\"play\",\"id\":\"nope\"}}"},
        {400, "invalid_request", "{\"press\":{\"action\":\"random\",\"id\":\"tiket\"}}"},
        {400, "invalid_category", "{\"press\":{\"action\":\"random\",\"category\":\"Dev!\"}}"},
        {404, "not_found", "{\"press\":{\"action\":\"random\",\"category\":\"nope\"}}"},
        /* the first change is fine, the second is not: nothing is saved */
        {404, "not_found", "{\"long\":{\"action\":\"none\"},\"press\":{\"action\":\"play\",\"id\":\"nope\"}}"},
        {400, "invalid_json", "{\"press\":"},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        tw_reset();
        storage_btn_binding_t before[STORAGE_BTN_EVENTS];
        memcpy(before, tw.button_map, sizeof(before));
        TEST_ASSERT_EQUAL_MESSAGE(bad[i].status, tw_call(WEB_METHOD_PATCH, BINDINGS_URI, TW_AUTH_ADMIN, bad[i].body),
                                  bad[i].body);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(bad[i].code, tw_error(), bad[i].body);
        TEST_ASSERT_EQUAL_MESSAGE(0, tw.button_set_calls, bad[i].body);
        TEST_ASSERT_EQUAL_MEMORY_MESSAGE(before, tw.button_map, sizeof(before), bad[i].body);
    }
}

TEST_CASE("web button: failed save, firmware without Bluetooth, no library", "[web]")
{
    tw_reset();
    tw.button_set_err = ESP_FAIL;
    EXPECT(500, "storage_error", tw_call(WEB_METHOD_PATCH, BINDINGS_URI, TW_AUTH_ADMIN, "{\"long\":{\"action\":\"none\"}}"));
    TEST_ASSERT_EQUAL(1, tw.button_set_calls);

    tw_reset();
    tw.button_available = false;
    EXPECT(501, "not_implemented", tw_call(WEB_METHOD_PATCH, BINDINGS_URI, TW_AUTH_ADMIN, "{\"long\":{\"action\":\"none\"}}"));
    TEST_ASSERT_EQUAL(0, tw.button_set_calls);
    EXPECT(200, "", tw_call(WEB_METHOD_GET, BUTTON_URI, TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItem(tw_json, "available")));
    TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItem(tw_json, "listening")));
    TEST_ASSERT_TRUE(cJSON_IsNull(cJSON_GetObjectItem(tw_json, "battery")));

    /* without the sound library a named sound or category cannot be checked; the whole library can */
    tw_reset();
    tw.available = false;
    EXPECT(503, "storage_unavailable",
           tw_call(WEB_METHOD_PATCH, BINDINGS_URI, TW_AUTH_ADMIN, "{\"press\":{\"action\":\"play\",\"id\":\"tiket\"}}"));
    EXPECT(503, "storage_unavailable",
           tw_call(WEB_METHOD_PATCH, BINDINGS_URI, TW_AUTH_ADMIN, "{\"press\":{\"action\":\"random\",\"category\":\"dev\"}}"));
    TEST_ASSERT_EQUAL(0, tw.button_set_calls);
    EXPECT(200, "", tw_call(WEB_METHOD_PATCH, BINDINGS_URI, TW_AUTH_ADMIN, "{\"press\":{\"action\":\"random\"}}"));
    TEST_ASSERT_EQUAL(1, tw.button_set_calls);
}
