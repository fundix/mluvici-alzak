/*
 * PATCH /sounds/{id} (components/web/web_api_sounds.c) against the fake firmware: a new id, title
 * or category without a new upload, validation before the storage, conflicts and storage errors.
 */
#include <stdio.h>
#include <string.h>
#include "test_web_fake.h"
#include "unity.h"

#define TIKET_URI "/api/v1/sounds/tiket"
#define SMIDOVINA "\xc5\xa0m\xc3\xad" "dovina" /* Šmídovina */

esp_err_t tw_fake_sound_update(const char *id, const char *new_id, const char *title, const char *category)
{
    tw.library_calls++;
    tw.update_calls++;
    snprintf(tw.update_new_id, sizeof(tw.update_new_id), "%s", new_id ? new_id : "");
    snprintf(tw.update_title, sizeof(tw.update_title), "%s", title ? title : "");
    snprintf(tw.update_category, sizeof(tw.update_category), "%s", category ? category : "");
    if (tw.update_err != ESP_OK) {
        return tw.update_err;
    }
    for (size_t i = 0; i < tw.n_sounds; i++) {
        storage_sound_t *s = &tw.sounds[i];
        if (strcmp(s->id, id) == 0) {
            if (new_id) {
                snprintf(s->id, sizeof(s->id), "%s", new_id);
            }
            if (title) {
                snprintf(s->title, sizeof(s->title), "%s", title);
            }
            if (category) {
                snprintf(s->category, sizeof(s->category), "%s", category);
            }
            return ESP_OK;
        }
    }
    return ESP_ERR_NOT_FOUND;
}

static const char *str(const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(tw_json, key);
    TEST_ASSERT_TRUE_MESSAGE(cJSON_IsString(v), key);
    return v->valuestring;
}

static bool listed(const char *id)
{
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_GET, "/api/v1/sounds", TW_AUTH_PLAYER, NULL));
    const cJSON *s;
    cJSON_ArrayForEach(s, cJSON_GetObjectItemCaseSensitive(tw_json, "sounds")) {
        if (strcmp(cJSON_GetObjectItemCaseSensitive(s, "id")->valuestring, id) == 0) {
            return true;
        }
    }
    return false;
}

TEST_CASE("web: patch gives a sound a new id, title and category", "[web]")
{
    tw_reset();
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_PATCH, TIKET_URI, TW_AUTH_ADMIN,
                                   "{\"id\":\"smidovina\",\"title\":\"" SMIDOVINA "\",\"category\":\"dev\"}"));
    TEST_ASSERT_EQUAL_STRING("smidovina", str("id"));
    TEST_ASSERT_EQUAL_STRING(SMIDOVINA, str("title"));
    TEST_ASSERT_EQUAL_STRING("dev", str("category"));
    TEST_ASSERT_EQUAL(12000, cJSON_GetObjectItemCaseSensitive(tw_json, "size_bytes")->valueint);
    TEST_ASSERT_EQUAL(1, tw.update_calls);
    TEST_ASSERT_EQUAL_STRING("smidovina", tw.update_new_id);
    TEST_ASSERT_TRUE(listed("smidovina"));
    TEST_ASSERT_FALSE(listed("tiket"));

    /* the title alone: no new id and no category reach the storage */
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_PATCH, "/api/v1/sounds/smidovina", TW_AUTH_ADMIN,
                                   "{\"title\":\"A m\xc3\xa1\xc5\xa1 na to tiket?\"}"));
    TEST_ASSERT_EQUAL_STRING("smidovina", str("id"));
    TEST_ASSERT_EQUAL_STRING("", tw.update_new_id);
    TEST_ASSERT_EQUAL_STRING("", tw.update_category);

    /* its own id is no conflict; a title of exactly 64 bytes fits */
    char body[96];
    char title[STORAGE_TITLE_MAX + 1];
    memset(title, 'a', STORAGE_TITLE_MAX);
    title[STORAGE_TITLE_MAX] = '\0';
    snprintf(body, sizeof(body), "{\"id\":\"smidovina\",\"title\":\"%s\"}", title);
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_PATCH, "/api/v1/sounds/smidovina", TW_AUTH_ADMIN, body));
    TEST_ASSERT_EQUAL_STRING(title, str("title"));
}

TEST_CASE("web: patch rejects bad requests before the storage", "[web]")
{
    static const struct {
        int status;
        const char *code;
        const char *body;
    } cases[] = {
        {400, "invalid_request", "{}"},
        {400, "unknown_field", "{\"name\":\"x\"}"},
        {400, "invalid_type", "{\"id\":5}"},
        {400, "invalid_type", "{\"title\":null}"},
        {400, "invalid_id", "{\"id\":\"Smidovina\"}"},
        {400, "invalid_id", "{\"id\":\"../tiket\"}"},
        {400, "invalid_id", "{\"id\":\"\"}"},
        {400, "invalid_title", "{\"title\":\"\"}"},
        {400, "invalid_title", "{\"title\":\"a\\u0001b\"}"},
        {400, "invalid_title", "{\"title\":\"a\\u007fb\"}"},
        {400, "invalid_category", "{\"category\":\"Office\"}"},
        {400, "invalid_category", "{\"category\":\"\"}"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        tw_reset();
        TEST_ASSERT_EQUAL_MESSAGE(cases[i].status, tw_call(WEB_METHOD_PATCH, TIKET_URI, TW_AUTH_ADMIN, cases[i].body),
                                  cases[i].body);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(cases[i].code, tw_error(), cases[i].body);
        TEST_ASSERT_EQUAL(0, tw.update_calls);
    }

    tw_reset();
    char body[96], title[STORAGE_TITLE_MAX + 2];
    memset(title, 'a', STORAGE_TITLE_MAX + 1);
    title[STORAGE_TITLE_MAX + 1] = '\0';
    snprintf(body, sizeof(body), "{\"title\":\"%s\"}", title);
    EXPECT(400, "invalid_title", tw_call(WEB_METHOD_PATCH, TIKET_URI, TW_AUTH_ADMIN, body));
    EXPECT(400, "invalid_json", tw_call(WEB_METHOD_PATCH, TIKET_URI, TW_AUTH_ADMIN, "{\"id\":"));
    EXPECT(400, "invalid_id", tw_call(WEB_METHOD_PATCH, "/api/v1/sounds/Tiket", TW_AUTH_ADMIN, "{\"title\":\"x\"}"));
    EXPECT(403, "forbidden", tw_call(WEB_METHOD_PATCH, TIKET_URI, TW_AUTH_PLAYER, "{\"title\":\"x\"}"));
    EXPECT(401, "unauthorized", tw_call(WEB_METHOD_PATCH, TIKET_URI, NULL, "{\"title\":\"x\"}"));
    TEST_ASSERT_EQUAL(0, tw.update_calls);
}

TEST_CASE("web: patch maps conflicts and storage errors", "[web]")
{
    tw_reset();
    EXPECT(404, "not_found", tw_call(WEB_METHOD_PATCH, "/api/v1/sounds/nic", TW_AUTH_ADMIN, "{\"title\":\"x\"}"));
    EXPECT(409, "id_taken", tw_call(WEB_METHOD_PATCH, TIKET_URI, TW_AUTH_ADMIN, "{\"id\":\"lokalne\"}"));
    tw.in_use = true;
    EXPECT(409, "busy", tw_call(WEB_METHOD_PATCH, TIKET_URI, TW_AUTH_ADMIN, "{\"id\":\"novy\"}"));
    TEST_ASSERT_EQUAL(0, tw.update_calls);
    /* a title or category may change while the sound plays: no file is renamed */
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_PATCH, TIKET_URI, TW_AUTH_ADMIN, "{\"title\":\"x\",\"category\":\"dev\"}"));
    TEST_ASSERT_EQUAL(1, tw.update_calls);
    tw_reset();
    tw.available = false;
    EXPECT(503, "storage_unavailable", tw_call(WEB_METHOD_PATCH, TIKET_URI, TW_AUTH_ADMIN, "{\"id\":\"novy\"}"));
    TEST_ASSERT_EQUAL(0, tw.update_calls);

    static const struct {
        esp_err_t err;
        int status;
        const char *code;
    } errors[] = {
        {ESP_ERR_NOT_FOUND, 404, "not_found"},       {ESP_ERR_NOT_ALLOWED, 409, "id_taken"},
        {ESP_ERR_INVALID_STATE, 409, "busy"},        {ESP_ERR_INVALID_ARG, 400, "invalid_request"},
        {ESP_FAIL, 500, "storage_error"},            {ESP_ERR_NO_MEM, 500, "storage_error"},
    };
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        tw_reset();
        tw.update_err = errors[i].err;
        EXPECT(errors[i].status, errors[i].code,
               tw_call(WEB_METHOD_PATCH, TIKET_URI, TW_AUTH_ADMIN, "{\"id\":\"novy\",\"category\":\"dev\"}"));
        TEST_ASSERT_EQUAL(1, tw.update_calls);
        TEST_ASSERT_EQUAL_STRING("dev", tw.update_category);
        TEST_ASSERT_TRUE(listed("tiket")); /* unchanged */
    }
}
