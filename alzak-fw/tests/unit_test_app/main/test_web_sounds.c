/*
 * REST API v1 core: GET /sounds, PUT and DELETE /sounds/{id} against the fake firmware of
 * test_web.c, including streamed uploads, storage error mapping and path traversal attempts.
 */
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "test_web_fake.h"
#include "unity.h"

static const cJSON *item(const cJSON *obj, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(obj, key);
    TEST_ASSERT_NOT_NULL_MESSAGE(v, key);
    return v;
}

static int put(const char *uri, size_t len)
{
    return tw_upload(uri, TW_AUTH_ADMIN, "audio/mpeg", len, (int64_t)len, 0, -1);
}

/* ---- GET /sounds ---- */

TEST_CASE("web: sounds lists the library and its categories", "[web]")
{
    tw_reset();
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_GET, "/api/v1/sounds", TW_AUTH_PLAYER, NULL));
    const cJSON *sounds = item(tw_json, "sounds");
    TEST_ASSERT_EQUAL(2, cJSON_GetArraySize(sounds));
    const cJSON *s = cJSON_GetArrayItem(sounds, 1);
    TEST_ASSERT_EQUAL_STRING("tiket", item(s, "id")->valuestring);
    TEST_ASSERT_EQUAL_STRING("A máš na to \"tiket\"? \\o/", item(s, "title")->valuestring); /* escaped */
    TEST_ASSERT_EQUAL_STRING("office", item(s, "category")->valuestring);
    TEST_ASSERT_EQUAL(12000, item(s, "size_bytes")->valueint);
    const cJSON *cats = item(tw_json, "categories");
    TEST_ASSERT_EQUAL(2, cJSON_GetArraySize(cats));
    TEST_ASSERT_EQUAL_STRING("dev", cJSON_GetArrayItem(cats, 0)->valuestring);
    TEST_ASSERT_EQUAL_STRING("office", cJSON_GetArrayItem(cats, 1)->valuestring);

    /* a long answer moves to the heap and stays valid JSON */
    tw_reset();
    tw.n_sounds = 0;
    for (int i = 0; i < TW_MAX_SOUNDS; i++) {
        storage_sound_t *x = &tw.sounds[tw.n_sounds++];
        snprintf(x->id, sizeof(x->id), "sound_%d", i);
        memset(x->title, 'x', STORAGE_TITLE_MAX);
        x->title[STORAGE_TITLE_MAX] = '\0';
        snprintf(x->category, sizeof(x->category), "cat%d", i % 3);
    }
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_GET, "/api/v1/sounds", TW_AUTH_PLAYER, NULL));
    TEST_ASSERT_NOT_NULL(tw_resp.heap_body);
    TEST_ASSERT_EQUAL(TW_MAX_SOUNDS, cJSON_GetArraySize(item(tw_json, "sounds")));
    TEST_ASSERT_EQUAL(3, cJSON_GetArraySize(item(tw_json, "categories")));

    tw_reset();
    tw.n_sounds = 0;
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_GET, "/api/v1/sounds", TW_AUTH_PLAYER, NULL));
    TEST_ASSERT_EQUAL(0, cJSON_GetArraySize(item(tw_json, "sounds")));

    tw.available = false;
    EXPECT(503, "storage_unavailable", tw_call(WEB_METHOD_GET, "/api/v1/sounds", TW_AUTH_PLAYER, NULL));
}

/* ---- ids ---- */

TEST_CASE("web: invalid sound ids never reach the storage", "[web]")
{
    static const char *bad[] = {
        "/api/v1/sounds/..%2f..%2fnvs", "/api/v1/sounds/%2e%2e", "/api/v1/sounds/..",
        "/api/v1/sounds/../status", "/api/v1/sounds/TIKET", "/api/v1/sounds/tik%20et",
        "/api/v1/sounds/tik et", "/api/v1/sounds/", "/api/v1/sounds/a/b", "/api/v1/sounds/tiket/",
        "/api/v1/sounds/ti.ket", "/api/v1/sounds/tiket%00", "/api/v1/sounds/\xc3\xa1",
        "/api/v1/sounds/a234567890123456789012345678901234567890123456789", /* 49 characters */
        "/api/v1/sounds/%2Faudio%2Ftiket.mp3",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        tw_reset();
        EXPECT(400, "invalid_id", put(bad[i], 100));
        TEST_ASSERT_EQUAL_MESSAGE(0, tw.library_calls + tw.in_use_checks, bad[i]);
        EXPECT(400, "invalid_id", tw_call(WEB_METHOD_DELETE, bad[i], TW_AUTH_ADMIN, NULL));
        TEST_ASSERT_EQUAL_MESSAGE(0, tw.library_calls + tw.in_use_checks, bad[i]);
    }
    tw_reset(); /* 48 characters is still an id */
    EXPECT(404, "not_found", tw_call(WEB_METHOD_DELETE, "/api/v1/sounds/a23456789012345678901234567890123456789012345678",
                                     TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_EQUAL(201, put("/api/v1/sounds/a-b_c-9", 10));
    TEST_ASSERT_EQUAL_STRING("a-b_c-9", tw.begin_id);
}

/* ---- PUT /sounds/{id} ---- */

TEST_CASE("web: upload streams the body in bounded chunks", "[web]")
{
    tw_reset();
    TEST_ASSERT_EQUAL(201, tw_upload("/api/v1/sounds/novy?title=Nov%C3%BD+zvuk&category=office", TW_AUTH_ADMIN,
                                     "audio/mpeg", 5000, 5000, 700, -1));
    TEST_ASSERT_EQUAL(8, tw.write_calls); /* the client delivered 700 bytes per read */
    TEST_ASSERT_EQUAL(5000, tw.written);
    TEST_ASSERT_TRUE(tw.data_ok);
    TEST_ASSERT_EQUAL(5000, tw.begin_expected);
    TEST_ASSERT_EQUAL_STRING("novy", tw.begin_id);
    TEST_ASSERT_EQUAL_STRING("Nov\xc3\xbd zvuk", tw.begin_title);
    TEST_ASSERT_EQUAL_STRING("office", tw.begin_category);
    TEST_ASSERT_EQUAL(1, tw.commit_calls);
    TEST_ASSERT_EQUAL(0, tw.abort_calls);
    TEST_ASSERT_EQUAL_STRING("novy", item(tw_json, "id")->valuestring);
    TEST_ASSERT_EQUAL_STRING("Nov\xc3\xbd zvuk", item(tw_json, "title")->valuestring);
    TEST_ASSERT_EQUAL_STRING("office", item(tw_json, "category")->valuestring);
    TEST_ASSERT_EQUAL(5000, item(tw_json, "size_bytes")->valueint);
    TEST_ASSERT_EQUAL(3, tw.n_sounds);

    /* a fast client: reads are capped by the 2 KiB buffer; replacing answers 200 */
    tw_reset();
    TEST_ASSERT_EQUAL(200, put("/api/v1/sounds/tiket", 10000));
    TEST_ASSERT_EQUAL(5, tw.write_calls);
    TEST_ASSERT_EQUAL(WEB_UPLOAD_CHUNK, tw.max_write);
    TEST_ASSERT_TRUE(tw.data_ok);
    TEST_ASSERT_TRUE(tw.begin_title_null);
    TEST_ASSERT_TRUE(tw.begin_category_null);
    TEST_ASSERT_EQUAL(10000, item(tw_json, "size_bytes")->valueint);

    tw_reset();
    TEST_ASSERT_EQUAL(201, tw_upload("/api/v1/sounds/a?&category=dev&", TW_AUTH_ADMIN,
                                     " Audio/MPEG ; charset=binary", 10, 10, 0, -1));
    TEST_ASSERT_EQUAL_STRING("dev", tw.begin_category);
}

TEST_CASE("web: upload rejects bad requests before the storage", "[web]")
{
    char long_title[100] = "/api/v1/sounds/novy?title=";
    memset(long_title + strlen(long_title), 'x', STORAGE_TITLE_MAX + 1);
    const struct { const char *uri, *ctype; int64_t len; int http; const char *code; } cases[] = {
        {"/api/v1/sounds/novy", "application/octet-stream", 100, 415, "unsupported_format"},
        {"/api/v1/sounds/novy", NULL, 100, 415, "unsupported_format"},
        {"/api/v1/sounds/novy", "audio/mpeg3", 100, 415, "unsupported_format"},
        {"/api/v1/sounds/novy", "audio/mpeg", -1, 411, "length_required"},
        {"/api/v1/sounds/novy", "audio/mpeg", 0, 400, "empty_body"},
        {"/api/v1/sounds/novy?title=", "audio/mpeg", 100, 400, "invalid_title"},
        {"/api/v1/sounds/novy?title", "audio/mpeg", 100, 400, "invalid_title"},
        {"/api/v1/sounds/novy?title=%zz", "audio/mpeg", 100, 400, "invalid_title"},
        {"/api/v1/sounds/novy?title=ab%4", "audio/mpeg", 100, 400, "invalid_title"},
        {"/api/v1/sounds/novy?title=a%00b", "audio/mpeg", 100, 400, "invalid_title"},
        {"/api/v1/sounds/novy?title=a%0Ab", "audio/mpeg", 100, 400, "invalid_title"},
        {"/api/v1/sounds/novy?title=%C3%28", "audio/mpeg", 100, 400, "invalid_title"},
        {"/api/v1/sounds/novy?title=%ED%A0%80", "audio/mpeg", 100, 400, "invalid_title"},
        {"/api/v1/sounds/novy?title=%C2%85", "audio/mpeg", 100, 400, "invalid_title"},
        {"/api/v1/sounds/novy?title=a&title=b", "audio/mpeg", 100, 400, "invalid_title"},
        {"/api/v1/sounds/novy?category=Office", "audio/mpeg", 100, 400, "invalid_category"},
        {"/api/v1/sounds/novy?category=a%2Fb", "audio/mpeg", 100, 400, "invalid_category"},
        {"/api/v1/sounds/novy?category=..", "audio/mpeg", 100, 400, "invalid_category"},
        {"/api/v1/sounds/novy?category=", "audio/mpeg", 100, 400, "invalid_category"},
        {"/api/v1/sounds/novy?category=a&category=b", "audio/mpeg", 100, 400, "invalid_category"},
        {"/api/v1/sounds/novy?foo=bar", "audio/mpeg", 100, 400, "invalid_query"},
        {long_title, "audio/mpeg", 100, 400, "invalid_title"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        tw_reset();
        TEST_ASSERT_EQUAL_MESSAGE(cases[i].http, tw_upload(cases[i].uri, TW_AUTH_ADMIN, cases[i].ctype, 100,
                                                           cases[i].len, 0, -1), cases[i].uri);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(cases[i].code, tw_error(), cases[i].uri);
        TEST_ASSERT_EQUAL_MESSAGE(0, tw.library_calls + tw.in_use_checks, cases[i].uri);
    }
    tw_reset();
    tw.available = false;
    EXPECT(503, "storage_unavailable", put("/api/v1/sounds/novy", 100));
    TEST_ASSERT_EQUAL(0, tw.begin_calls);
    tw_reset();
    tw.in_use = true;
    EXPECT(409, "busy", put("/api/v1/sounds/tiket", 100));
    TEST_ASSERT_EQUAL(0, tw.begin_calls);
}

TEST_CASE("web: upload maps storage errors and aborts on failure", "[web]")
{
    static const struct { esp_err_t err; int http; const char *code; } begin[] = {
        {ESP_ERR_INVALID_ARG, 400, "invalid_request"}, {ESP_ERR_NO_MEM, 507, "insufficient_storage"},
        {ESP_ERR_INVALID_SIZE, 507, "library_full"},   {ESP_ERR_INVALID_STATE, 409, "busy"},
        {ESP_FAIL, 500, "storage_error"},
    };
    for (size_t i = 0; i < sizeof(begin) / sizeof(begin[0]); i++) {
        tw_reset();
        tw.begin_err = begin[i].err;
        EXPECT(begin[i].http, begin[i].code, put("/api/v1/sounds/novy", 3000));
        TEST_ASSERT_EQUAL(0, tw.write_calls + tw.commit_calls + tw.abort_calls);
    }
    tw_reset();
    tw.begin_err = ESP_ERR_INVALID_STATE;
    tw.unavailable_on_begin = true;
    EXPECT(503, "storage_unavailable", put("/api/v1/sounds/novy", 3000));

    static const struct { esp_err_t err; int http; const char *code; } commit[] = {
        {ESP_ERR_NOT_SUPPORTED, 415, "unsupported_format"}, {ESP_ERR_INVALID_RESPONSE, 415, "unsupported_format"},
        {ESP_ERR_NO_MEM, 507, "insufficient_storage"},      {ESP_ERR_INVALID_SIZE, 507, "library_full"},
        {ESP_FAIL, 500, "storage_error"},
    };
    for (size_t i = 0; i < sizeof(commit) / sizeof(commit[0]); i++) {
        tw_reset();
        tw.commit_err = commit[i].err;
        EXPECT(commit[i].http, commit[i].code, put("/api/v1/sounds/tiket", 3000));
        TEST_ASSERT_EQUAL(1, tw.commit_calls);
        TEST_ASSERT_EQUAL(0, tw.abort_calls); /* commit frees the upload itself */
        TEST_ASSERT_EQUAL(12000, tw.sounds[1].size_bytes); /* the old version stays */
    }
    tw_reset();
    tw.commit_err = ESP_ERR_NOT_SUPPORTED;
    put("/api/v1/sounds/novy", 3000);
    TEST_ASSERT_NOT_NULL(cJSON_GetObjectItem(tw_json, "detail"));

    static const struct { esp_err_t err; int http; const char *code; } write[] = {
        {ESP_ERR_NO_MEM, 507, "insufficient_storage"}, {ESP_FAIL, 500, "storage_error"},
    };
    for (size_t i = 0; i < sizeof(write) / sizeof(write[0]); i++) {
        tw_reset();
        tw.write_fail_at = 2;
        tw.write_err = write[i].err;
        EXPECT(write[i].http, write[i].code, put("/api/v1/sounds/novy", 6000));
        TEST_ASSERT_EQUAL(2, tw.write_calls);
        TEST_ASSERT_EQUAL(1, tw.abort_calls);
        TEST_ASSERT_EQUAL(0, tw.commit_calls);
    }

    /* the connection breaks, or the client closes before the announced length */
    tw_reset();
    EXPECT(400, "body_incomplete", tw_upload("/api/v1/sounds/novy", TW_AUTH_ADMIN, "audio/mpeg", 5000, 5000, 1000, 3000));
    TEST_ASSERT_TRUE(tw_resp.close_connection);
    TEST_ASSERT_EQUAL(3000, tw.written);
    TEST_ASSERT_EQUAL(1, tw.abort_calls);
    TEST_ASSERT_EQUAL(0, tw.commit_calls);
    tw_reset();
    EXPECT(400, "body_incomplete", tw_upload("/api/v1/sounds/novy", TW_AUTH_ADMIN, "audio/mpeg", 3000, 5000, 0, -1));
    TEST_ASSERT_TRUE(tw_resp.close_connection);
    TEST_ASSERT_EQUAL(1, tw.abort_calls);
    TEST_ASSERT_EQUAL(0, tw.commit_calls);

    /* the sound was queued while its new version arrived */
    tw_reset();
    tw.busy_from_check = 2;
    EXPECT(409, "busy", put("/api/v1/sounds/tiket", 3000));
    TEST_ASSERT_EQUAL(1, tw.abort_calls);
    TEST_ASSERT_EQUAL(0, tw.commit_calls);
}

/* ---- DELETE /sounds/{id} ---- */

TEST_CASE("web: delete maps unknown, busy and stored sounds", "[web]")
{
    tw_reset();
    EXPECT(404, "not_found", tw_call(WEB_METHOD_DELETE, "/api/v1/sounds/nic", TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_EQUAL(0, tw.delete_calls);
    tw.in_use = true;
    EXPECT(409, "busy", tw_call(WEB_METHOD_DELETE, "/api/v1/sounds/tiket", TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_EQUAL(0, tw.delete_calls);
    tw.in_use = false;
    TEST_ASSERT_EQUAL(204, tw_call(WEB_METHOD_DELETE, "/api/v1/sounds/tiket", TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_NULL(web_response_body(&tw_resp));
    TEST_ASSERT_EQUAL(1, tw.n_sounds);
    tw.delete_err = ESP_FAIL;
    EXPECT(500, "storage_error", tw_call(WEB_METHOD_DELETE, "/api/v1/sounds/lokalne", TW_AUTH_ADMIN, NULL));
    tw_reset();
    tw.available = false;
    EXPECT(503, "storage_unavailable", tw_call(WEB_METHOD_DELETE, "/api/v1/sounds/tiket", TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_EQUAL(0, tw.library_calls);
}

/* ---- memory ---- */

static void request_mix(void)
{
    tw_call(WEB_METHOD_GET, "/api/v1/status", TW_AUTH_PLAYER, NULL);
    tw_call(WEB_METHOD_GET, "/api/v1/sounds", TW_AUTH_PLAYER, NULL);
    tw_call(WEB_METHOD_POST, "/api/v1/play", TW_AUTH_PLAYER, "{\"id\":\"tiket\",\"priority\":\"high\"}");
    tw_call(WEB_METHOD_POST, "/api/v1/play", TW_AUTH_PLAYER, "{\"id\":\"tiket\",\"x\":[1]}");
    tw_call(WEB_METHOD_PATCH, "/api/v1/settings", TW_AUTH_PLAYER, "{\"volume\":20}");
    put("/api/v1/sounds/tiket?title=T", 5000);
    tw.commit_err = ESP_ERR_NOT_SUPPORTED;
    put("/api/v1/sounds/tiket", 3000);
    tw.commit_err = ESP_OK;
    tw_upload("/api/v1/sounds/tiket", TW_AUTH_ADMIN, "audio/mpeg", 100, 5000, 0, -1);
    tw_call(WEB_METHOD_DELETE, "/api/v1/sounds/nic", TW_AUTH_ADMIN, NULL);
}

TEST_CASE("web: repeated requests do not leak heap", "[web]")
{
    tw_reset();
    request_mix(); /* first use may allocate lazily */
    tw_reset();
    size_t before = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    for (int i = 0; i < 20; i++) {
        request_mix();
    }
    tw_reset();
    size_t after = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    TEST_ASSERT_INT_WITHIN(64, (int)before, (int)after);
}
