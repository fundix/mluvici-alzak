/*
 * REST API v1 core (components/web/web_api.c) against a fake firmware: tokens, routing,
 * POST /play, POST /stop, PATCH /settings and GET /status. The sound library is in test_web_sounds.c.
 */
#include <stdio.h>
#include <string.h>
#include "test_web_fake.h"
#include "unity.h"

/* ---- fake firmware ---- */

tw_fake_t tw;
web_response_t tw_resp;
cJSON *tw_json;

static player_result_t fake_play(const char *name, player_priority_t priority, bool category)
{
    tw.play_calls++;
    tw.played_category = category;
    tw.priority = priority;
    snprintf(tw.played, sizeof(tw.played), "%s", name);
    return tw.next_play;
}
static player_result_t fake_play_id(const char *id, player_priority_t p) { return fake_play(id, p, false); }
static player_result_t fake_play_category(const char *c, player_priority_t p) { return fake_play(c, p, true); }
static void fake_stop(void) { tw.stop_calls++; }
static void fake_set_muted(bool m) { tw.muted = m; tw.set_muted_calls++; }
static bool fake_is_muted(void) { return tw.muted; }
static void fake_set_volume(uint8_t v) { tw.volume = v; tw.set_volume_calls++; }
static uint8_t fake_get_volume(void) { return tw.volume; }

static bool fake_in_use(const char *id)
{
    (void)id;
    tw.in_use_checks++;
    return tw.in_use || (tw.busy_from_check > 0 && tw.in_use_checks >= tw.busy_from_check);
}

static void fake_player_info(player_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->playing = tw.playing;
    if (tw.playing) {
        strcpy(out->current_id, "tiket");
    }
    out->current_request_id = 42;
    out->queue_len = 2;
}

static void fake_stats(audio_engine_stats_t *out)
{
    memset(out, 0, sizeof(*out));
    out->underruns = 3;
    out->failed = 1;
}

static esp_err_t fake_secret(storage_secret_t which, char *out, size_t len)
{
    const char *s = which == STORAGE_SECRET_PLAYER_TOKEN ? TW_PLAYER_TOKEN
                  : which == STORAGE_SECRET_ADMIN_TOKEN  ? TW_ADMIN_TOKEN : "softap-pass";
    snprintf(out, len, "%s", s);
    return ESP_OK;
}

static esp_err_t fake_load(storage_settings_t *out)
{
    *out = tw.stored;
    return tw.load_err;
}

static esp_err_t fake_save(const storage_settings_t *s)
{
    tw.save_calls++;
    if (tw.save_err == ESP_OK) {
        tw.stored = *s;
    }
    return tw.save_err;
}

static bool fake_available(void) { return tw.available; }
static size_t fake_count(void) { tw.library_calls++; return tw.n_sounds; }

static int find_sound(const char *id)
{
    for (size_t i = 0; i < tw.n_sounds; i++) {
        if (strcmp(tw.sounds[i].id, id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static size_t fake_ids(const char *category, char (*ids)[STORAGE_ID_MAX + 1], size_t max)
{
    tw.library_calls++;
    size_t n = 0;
    for (size_t i = 0; i < tw.n_sounds && n < max; i++) {
        if (!category || strcmp(category, tw.sounds[i].category) == 0) {
            strcpy(ids[n++], tw.sounds[i].id);
        }
    }
    return n;
}

static esp_err_t fake_get(const char *id, storage_sound_t *out)
{
    tw.library_calls++;
    int i = find_sound(id);
    if (i < 0) {
        return ESP_ERR_NOT_FOUND;
    }
    *out = tw.sounds[i];
    return ESP_OK;
}

static size_t fake_categories(char (*out)[STORAGE_CATEGORY_MAX + 1], size_t max)
{
    tw.library_calls++;
    size_t n = 0;
    for (size_t i = 0; i < tw.n_sounds; i++) { /* sorted insert of distinct names */
        const char *c = tw.sounds[i].category;
        size_t pos = 0;
        while (pos < n && strcmp(out[pos], c) < 0) {
            pos++;
        }
        if ((pos < n && strcmp(out[pos], c) == 0) || n == max) {
            continue;
        }
        memmove(out[pos + 1], out[pos], (n - pos) * sizeof(out[0]));
        strcpy(out[pos], c);
        n++;
    }
    return n;
}

static esp_err_t fake_fs_info(size_t *total, size_t *used)
{
    tw.library_calls++;
    *total = 983040;
    *used = 24576;
    return ESP_OK;
}

static esp_err_t fake_delete(const char *id)
{
    tw.library_calls++;
    tw.delete_calls++;
    if (tw.delete_err != ESP_OK) {
        return tw.delete_err;
    }
    int i = find_sound(id);
    if (i < 0) {
        return ESP_ERR_NOT_FOUND;
    }
    memmove(&tw.sounds[i], &tw.sounds[i + 1], (tw.n_sounds - (size_t)i - 1) * sizeof(tw.sounds[0]));
    tw.n_sounds--;
    return ESP_OK;
}

static uint8_t pattern(size_t i) { return (uint8_t)(i * 7 + 3); }

static esp_err_t fake_begin(const char *id, const char *title, const char *category, size_t expected,
                            storage_upload_t **out)
{
    tw.library_calls++;
    tw.begin_calls++;
    snprintf(tw.begin_id, sizeof(tw.begin_id), "%s", id);
    snprintf(tw.begin_title, sizeof(tw.begin_title), "%s", title ? title : "");
    snprintf(tw.begin_category, sizeof(tw.begin_category), "%s", category ? category : "");
    tw.begin_title_null = !title;
    tw.begin_category_null = !category;
    tw.begin_expected = expected;
    if (tw.unavailable_on_begin) {
        tw.available = false;
    }
    if (tw.begin_err != ESP_OK) {
        return tw.begin_err;
    }
    *out = (storage_upload_t *)&tw; /* opaque handle: never dereferenced by the API */
    return ESP_OK;
}

static esp_err_t fake_write(storage_upload_t *up, const void *data, size_t len)
{
    TEST_ASSERT_EQUAL_PTR(&tw, up);
    tw.library_calls++;
    tw.write_calls++;
    if (tw.write_calls == tw.write_fail_at) {
        return tw.write_err;
    }
    const uint8_t *d = data;
    for (size_t i = 0; i < len; i++) {
        tw.data_ok = tw.data_ok && d[i] == pattern(tw.written + i);
    }
    tw.written += len;
    tw.max_write = len > tw.max_write ? len : tw.max_write;
    return ESP_OK;
}

static esp_err_t fake_commit(storage_upload_t *up)
{
    TEST_ASSERT_EQUAL_PTR(&tw, up);
    tw.library_calls++;
    tw.commit_calls++;
    if (tw.commit_err != ESP_OK) {
        return tw.commit_err;
    }
    int i = find_sound(tw.begin_id);
    if (i < 0) {
        TEST_ASSERT_LESS_THAN(TW_MAX_SOUNDS, tw.n_sounds);
        i = (int)tw.n_sounds++;
    }
    storage_sound_t *s = &tw.sounds[i];
    snprintf(s->id, sizeof(s->id), "%s", tw.begin_id);
    snprintf(s->title, sizeof(s->title), "%s", tw.begin_title_null ? tw.begin_id : tw.begin_title);
    snprintf(s->category, sizeof(s->category), "%s", tw.begin_category_null ? "default" : tw.begin_category);
    s->size_bytes = (uint32_t)tw.written;
    return ESP_OK;
}

static void fake_abort(storage_upload_t *up)
{
    TEST_ASSERT_EQUAL_PTR(&tw, up);
    tw.library_calls++;
    tw.abort_calls++;
}

static void fake_net(network_status_t *out) { *out = tw.net; }
static const char *fake_version(void) { return "test-1.0"; }

static void fake_heap(web_heap_info_t *out)
{
    out->free_bytes = 100000;
    out->min_free_bytes = 80000;
    out->largest_block = 60000;
}

static uint32_t fake_uptime(void) { return 123; }

/* firmware update: the handle is &tw, never dereferenced by the API */
static void fake_fw_info(fw_update_info_t *out) { *out = tw.fw; }
static esp_err_t fake_ota_begin(size_t len, fw_update_t **out)
{
    tw.ota_begin_calls++;
    tw.ota_expected = len;
    if (tw.ota_begin_err != ESP_OK) {
        return tw.ota_begin_err;
    }
    *out = (fw_update_t *)&tw;
    return ESP_OK;
}
static esp_err_t fake_ota_write(fw_update_t *u, const void *data, size_t len)
{
    TEST_ASSERT_EQUAL_PTR(&tw, u);
    TEST_ASSERT_TRUE(tw.maintenance); /* the player is stopped before the flash is written */
    tw.ota_write_calls++;
    if (tw.ota_write_calls == tw.ota_write_fail_at) {
        return tw.ota_write_err;
    }
    const uint8_t *d = data;
    for (size_t i = 0; i < len; i++) {
        tw.data_ok = tw.data_ok && d[i] == pattern(tw.ota_written + i);
    }
    tw.ota_written += len;
    return ESP_OK;
}
static esp_err_t fake_ota_finish(fw_update_t *u, char *version, size_t len)
{
    TEST_ASSERT_EQUAL_PTR(&tw, u);
    tw.ota_finish_calls++;
    if (tw.ota_finish_err == ESP_OK) {
        snprintf(version, len, "%s", "test-2.0");
    }
    return tw.ota_finish_err;
}
static void fake_ota_abort(fw_update_t *u)
{
    TEST_ASSERT_EQUAL_PTR(&tw, u);
    tw.ota_abort_calls++;
}
static const char *fake_ota_reason(void) { return "image of another project than Alzak"; }
static void fake_maintenance(bool on)
{
    tw.maintenance = on;
    if (on) {
        tw.maintenance_on++;
    } else {
        tw.maintenance_off++;
    }
}
static void fake_restart(void) { tw.restart_calls++; }

const web_backend_t tw_backend = {
    .play_id = fake_play_id, .play_category = fake_play_category, .stop = fake_stop,
    .set_muted = fake_set_muted, .is_muted = fake_is_muted, .sound_in_use = fake_in_use,
    .player_info = fake_player_info, .set_volume = fake_set_volume, .get_volume = fake_get_volume,
    .engine_stats = fake_stats, .secret_get = fake_secret, .settings_load = fake_load,
    .settings_save = fake_save, .sounds_available = fake_available, .sound_count = fake_count,
    .sound_ids = fake_ids, .sound_get = fake_get, .categories = fake_categories, .fs_info = fake_fs_info,
    .sound_delete = fake_delete, .upload_begin = fake_begin, .upload_write = fake_write,
    .upload_commit = fake_commit, .upload_abort = fake_abort, .network_status = fake_net,
    .version = fake_version, .heap_info = fake_heap, .uptime_s = fake_uptime,
    .firmware_info = fake_fw_info, .ota_begin = fake_ota_begin, .ota_write = fake_ota_write,
    .ota_finish = fake_ota_finish, .ota_abort = fake_ota_abort, .ota_reject_reason = fake_ota_reason,
    .set_maintenance = fake_maintenance, .restart_soon = fake_restart,
    .button_available = tw_fake_button_available, .button_info = tw_fake_button_info,
    .button_map_get = tw_fake_button_map_get, .button_map_set = tw_fake_button_map_set,
    .sound_update = tw_fake_sound_update,
};

static void add_sound(const char *id, const char *title, const char *category, uint32_t size)
{
    storage_sound_t *s = &tw.sounds[tw.n_sounds++];
    snprintf(s->id, sizeof(s->id), "%s", id);
    snprintf(s->title, sizeof(s->title), "%s", title);
    snprintf(s->category, sizeof(s->category), "%s", category);
    s->size_bytes = size;
}

void tw_reset(void)
{
    web_response_free(&tw_resp);
    cJSON_Delete(tw_json);
    tw_json = NULL;
    memset(&tw, 0, sizeof(tw));
    tw.available = true;
    tw.volume = 25;
    tw.stored = (storage_settings_t){.volume_pct = 25, .muted = false, .bt_keyboard_enabled = false};
    tw.data_ok = true;
    tw.next_play = (player_result_t){.status = PLAYER_QUEUED, .request_id = 42, .id = "tiket"};
    add_sound("lokalne", "Mně to lokálně funguje!", "dev", 11000);
    add_sound("tiket", "A máš na to \"tiket\"? \\o/", "office", 12000);
    tw.net = (network_status_t){.wifi = NETWORK_WIFI_CONNECTED, .ssid = "office", .ip = "192.168.1.50", .rssi = -60};
    tw.fw = (fw_update_info_t){.updates_accepted = false, .version = "test-1.0", .running = "ota_0"};
    tw_button_reset();
}

/* ---- requests ---- */

typedef struct {
    const char *text; /* JSON body, or NULL for the generated binary pattern */
    size_t len, pos, chunk;
    long fail_after;
    int calls;
} tw_src_t;

static tw_src_t s_src;

static int src_recv(void *ctx, char *buf, size_t len)
{
    tw_src_t *s = ctx;
    s->calls++;
    if (s->fail_after >= 0 && s->pos >= (size_t)s->fail_after) {
        return -1;
    }
    size_t n = s->len - s->pos;
    n = n > len ? len : n;
    n = (s->chunk && n > s->chunk) ? s->chunk : n;
    for (size_t i = 0; i < n; i++) {
        buf[i] = s->text ? s->text[s->pos + i] : (char)pattern(s->pos + i);
    }
    s->pos += n;
    return (int)n;
}

int tw_run(const web_request_t *req)
{
    web_response_free(&tw_resp);
    cJSON_Delete(tw_json);
    tw_json = NULL;
    web_api_handle(&tw_backend, req, &tw_resp);
    const char *body = web_response_body(&tw_resp);
    if (body) {
        TEST_ASSERT_EQUAL(strlen(body), tw_resp.body_len);
        tw_json = cJSON_Parse(body);
        TEST_ASSERT_NOT_NULL_MESSAGE(tw_json, body); /* every answer is valid JSON */
    }
    return tw_resp.status;
}

int tw_call(web_method_t method, const char *uri, const char *auth, const char *body)
{
    s_src = (tw_src_t){.text = body, .len = body ? strlen(body) : 0, .fail_after = -1};
    web_request_t req = {
        .method = method, .uri = uri, .authorization = auth,
        .content_type = body ? "application/json" : NULL,
        .content_length = body ? (int64_t)s_src.len : -1,
        .recv = src_recv, .recv_ctx = &s_src,
    };
    return tw_run(&req);
}

int tw_send(web_method_t method, const char *uri, const char *auth, const char *content_type, size_t available,
            int64_t content_length, size_t chunk, long fail_after)
{
    s_src = (tw_src_t){.len = available, .chunk = chunk, .fail_after = fail_after};
    web_request_t req = {
        .method = method, .uri = uri, .authorization = auth, .content_type = content_type,
        .content_length = content_length, .recv = src_recv, .recv_ctx = &s_src,
    };
    return tw_run(&req);
}

int tw_upload(const char *uri, const char *auth, const char *content_type, size_t available,
              int64_t content_length, size_t chunk, long fail_after)
{
    return tw_send(WEB_METHOD_PUT, uri, auth, content_type, available, content_length, chunk, fail_after);
}

int tw_recv_calls(void) { return s_src.calls; }

const char *tw_error(void)
{
    const cJSON *e = cJSON_GetObjectItem(tw_json, "error");
    return cJSON_IsString(e) ? e->valuestring : "";
}

/* ---- tokens and routing ---- */

TEST_CASE("web: every endpoint needs a token and the right role", "[web]")
{
    static const struct {
        web_method_t method;
        const char *uri, *body;
        int player, admin;
    } cases[] = {
        {WEB_METHOD_GET, "/api/v1/status", NULL, 200, 200},
        {WEB_METHOD_GET, "/api/v1/sounds", NULL, 200, 200},
        {WEB_METHOD_POST, "/api/v1/play", "{\"id\":\"tiket\"}", 202, 202},
        {WEB_METHOD_POST, "/api/v1/stop", NULL, 200, 200},
        {WEB_METHOD_PATCH, "/api/v1/settings", "{\"volume\":30,\"muted\":false}", 200, 200},
        {WEB_METHOD_PATCH, "/api/v1/settings", "{\"bt_keyboard_enabled\":true}", 403, 200},
        {WEB_METHOD_DELETE, "/api/v1/sounds/lokalne", NULL, 403, 204},
        {WEB_METHOD_POST, "/api/v1/ota", NULL, 403, 501},
    };
    static const char *bad_auth[] = {
        NULL, "", "Basic " TW_ADMIN_TOKEN, "Bearer", "Bearer ", "Bearer wrong", TW_ADMIN_TOKEN,
        "Bearer " TW_ADMIN_TOKEN "0", "Bearer " TW_PLAYER_TOKEN "0", "Bearer fedcba9876543210",
        "Bearer FEDCBA9876543210FEDCBA9876543210", "BearerX" TW_ADMIN_TOKEN,
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        for (size_t k = 0; k < sizeof(bad_auth) / sizeof(bad_auth[0]); k++) {
            tw_reset();
            EXPECT(401, "unauthorized", tw_call(cases[i].method, cases[i].uri, bad_auth[k], cases[i].body));
            TEST_ASSERT_TRUE(tw_resp.www_authenticate);
            TEST_ASSERT_EQUAL(0, tw.play_calls + tw.stop_calls + tw.save_calls + tw.library_calls);
        }
        tw_reset();
        TEST_ASSERT_EQUAL_MESSAGE(cases[i].player, tw_call(cases[i].method, cases[i].uri, TW_AUTH_PLAYER,
                                                           cases[i].body), cases[i].uri);
        if (cases[i].player == 403) {
            TEST_ASSERT_EQUAL_STRING("forbidden", tw_error());
            TEST_ASSERT_EQUAL(0, tw.save_calls + tw.delete_calls + tw.set_volume_calls);
        }
        tw_reset();
        TEST_ASSERT_EQUAL_MESSAGE(cases[i].admin, tw_call(cases[i].method, cases[i].uri, TW_AUTH_ADMIN,
                                                          cases[i].body), cases[i].uri);
    }
    /* uploads: the player token can never change the library */
    tw_reset();
    EXPECT(403, "forbidden", tw_upload("/api/v1/sounds/novy", TW_AUTH_PLAYER, "audio/mpeg", 100, 100, 0, -1));
    TEST_ASSERT_EQUAL(0, tw.library_calls);
    TEST_ASSERT_EQUAL(201, tw_upload("/api/v1/sounds/novy", TW_AUTH_ADMIN, "audio/mpeg", 100, 100, 0, -1));
}

TEST_CASE("web: bearer header parsing", "[web]")
{
    tw_reset();
    TEST_ASSERT_EQUAL(WEB_ROLE_ADMIN, web_api_authenticate(&tw_backend, TW_AUTH_ADMIN));
    TEST_ASSERT_EQUAL(WEB_ROLE_PLAYER, web_api_authenticate(&tw_backend, TW_AUTH_PLAYER));
    TEST_ASSERT_EQUAL(WEB_ROLE_ADMIN, web_api_authenticate(&tw_backend, "bearer " TW_ADMIN_TOKEN));
    TEST_ASSERT_EQUAL(WEB_ROLE_PLAYER, web_api_authenticate(&tw_backend, " BEARER \t" TW_PLAYER_TOKEN "  "));
    TEST_ASSERT_EQUAL(WEB_ROLE_NONE, web_api_authenticate(&tw_backend, "Bearer " TW_PLAYER_TOKEN " x"));
    char longer[100];
    snprintf(longer, sizeof(longer), "Bearer %s%s", TW_ADMIN_TOKEN, TW_ADMIN_TOKEN "a");
    TEST_ASSERT_EQUAL(WEB_ROLE_NONE, web_api_authenticate(&tw_backend, longer));
}

TEST_CASE("web: unknown paths and methods", "[web]")
{
    tw_reset();
    EXPECT(404, "not_found", tw_call(WEB_METHOD_GET, "/api/v1/nothing", TW_AUTH_ADMIN, NULL));
    EXPECT(404, "not_found", tw_call(WEB_METHOD_GET, "/api/v1/status/", TW_AUTH_ADMIN, NULL));
    EXPECT(404, "not_found", tw_call(WEB_METHOD_GET, "/api/v2/status", TW_AUTH_ADMIN, NULL));
    EXPECT(404, "not_found", tw_call(WEB_METHOD_GET, "/api/v1", TW_AUTH_ADMIN, NULL));
    EXPECT(405, "method_not_allowed", tw_call(WEB_METHOD_GET, "/api/v1/play", TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_EQUAL_STRING("POST", tw_resp.allow);
    EXPECT(405, "method_not_allowed", tw_call(WEB_METHOD_GET, "/api/v1/sounds/tiket", TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_EQUAL_STRING("PUT, PATCH, DELETE", tw_resp.allow);
    EXPECT(405, "method_not_allowed", tw_call(WEB_METHOD_OTHER, "/api/v1/status", TW_AUTH_ADMIN, NULL));
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_GET, "/api/v1/status?x=1", TW_AUTH_PLAYER, NULL));
}

