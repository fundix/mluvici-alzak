/*
 * REST API v1 core: routing and the small endpoints (status, play, stop, settings). The sound
 * library is in web_api_sounds.c, firmware updates in web_api_ota.c, the Bluetooth button in
 * web_api_button.c.
 */
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "bt_hid.h"
#include "cJSON.h"
#include "esp_log.h"
#include "web_api_priv.h"

static const char *TAG = "web_api";

/* ---- endpoints ---- */

static const char *wifi_state_name(network_wifi_state_t s)
{
    switch (s) {
    case NETWORK_WIFI_UNCONFIGURED: return "unconfigured";
    case NETWORK_WIFI_CONNECTING:   return "connecting";
    case NETWORK_WIFI_CONNECTED:    return "connected";
    case NETWORK_WIFI_RETRYING:     return "retrying";
    }
    return "unknown";
}

static const char *nonempty(char *s, size_t size)
{
    s[size - 1] = '\0';
    return s[0] ? s : NULL;
}

/* role: of the caller's token, so the web UI knows whether to offer the admin section */
static void handle_status(const web_backend_t *be, web_role_t role, web_response_t *resp)
{
    player_info_t pi;
    network_status_t ns;
    audio_engine_stats_t st;
    web_heap_info_t heap;
    be->player_info(&pi);
    be->network_status(&ns);
    be->engine_stats(&st);
    be->heap_info(&heap);
    bool available = be->sounds_available();
    size_t total = 0, used = 0, sounds = 0;
    if (available) {
        if (be->fs_info(&total, &used) != ESP_OK) {
            total = used = 0;
        }
        sounds = be->sound_count();
    }
    bool connected = ns.wifi == NETWORK_WIFI_CONNECTED;

    web_json_t j;
    web_resp_writer(resp, &j);
    wj_reserve(&j, 800);
    wj_obj_begin(&j);
    wj_kstr(&j, "version", be->version());
    wj_kstr(&j, "role", role == WEB_ROLE_ADMIN ? "admin" : "player");
    wj_key(&j, "player");
    wj_obj_begin(&j);
    wj_kstr(&j, "state", pi.playing ? "playing" : "idle");
    wj_kstr(&j, "id", pi.playing ? nonempty(pi.current_id, sizeof(pi.current_id)) : NULL);
    wj_kuint(&j, "request_id", pi.current_request_id);
    wj_kuint(&j, "queue", pi.queue_len);
    wj_obj_end(&j);
    wj_kuint(&j, "volume", be->get_volume());
    wj_kbool(&j, "muted", be->is_muted());
    wj_key(&j, "storage");
    wj_obj_begin(&j);
    wj_kbool(&j, "available", available);
    wj_kuint(&j, "total_bytes", total);
    wj_kuint(&j, "used_bytes", used);
    wj_kuint(&j, "sounds", sounds);
    wj_obj_end(&j);
    wj_key(&j, "heap");
    wj_obj_begin(&j);
    wj_kuint(&j, "free", heap.free_bytes);
    wj_kuint(&j, "min", heap.min_free_bytes);
    wj_kuint(&j, "largest", heap.largest_block);
    wj_obj_end(&j);
    wj_key(&j, "wifi");
    wj_obj_begin(&j);
    wj_kstr(&j, "state", wifi_state_name(ns.wifi));
    wj_kstr(&j, "ssid", nonempty(ns.ssid, sizeof(ns.ssid)));
    wj_kstr(&j, "ip", connected ? nonempty(ns.ip, sizeof(ns.ip)) : NULL);
    wj_key(&j, "rssi");
    if (connected) {
        wj_int(&j, ns.rssi);
    } else {
        wj_null(&j);
    }
    wj_kbool(&j, "ap_active", ns.ap_active);
    wj_kuint(&j, "service_remaining_s", ns.service_remaining_s);
    wj_obj_end(&j);
    wj_kstr(&j, "bluetooth", bt_hid_state_name(bt_hid_get_state()));
    fw_update_info_t fw;
    be->firmware_info(&fw);
    wj_key(&j, "firmware");
    wj_obj_begin(&j);
    wj_kbool(&j, "updates", fw.updates_accepted);
    wj_kstr(&j, "partition", nonempty(fw.running, sizeof(fw.running)));
    wj_kbool(&j, "pending_verify", fw.pending_verify);
    wj_kstr(&j, "rolled_back", nonempty(fw.rolled_back, sizeof(fw.rolled_back)));
    wj_obj_end(&j);
    wj_key(&j, "audio");
    wj_obj_begin(&j);
    wj_kuint(&j, "underruns", st.underruns);
    wj_kuint(&j, "failed", st.failed);
    wj_obj_end(&j);
    wj_kuint(&j, "uptime_s", be->uptime_s());
    wj_obj_end(&j);
    web_resp_json(resp, 200, &j);
}

static void answer_play(web_response_t *resp, const player_result_t *r)
{
    web_json_t j;
    switch (r->status) {
    case PLAYER_QUEUED: {
        char id[PLAYER_ID_MAX + 1];
        memcpy(id, r->id, sizeof(id));
        id[PLAYER_ID_MAX] = '\0';
        web_resp_writer(resp, &j);
        wj_obj_begin(&j);
        wj_kuint(&j, "request_id", r->request_id);
        wj_kstr(&j, "id", id);
        wj_kstr(&j, "state", "queued");
        wj_obj_end(&j);
        web_resp_json(resp, 202, &j);
        return;
    }
    case PLAYER_ERR_NOT_FOUND:   web_resp_error(resp, 404, "not_found", NULL); return;
    case PLAYER_ERR_MUTED:       web_resp_error(resp, 409, "muted", NULL); return;
    case PLAYER_ERR_DUPLICATE:   web_resp_error(resp, 429, "duplicate", NULL); return;
    case PLAYER_ERR_QUEUE_FULL:  web_resp_error(resp, 429, "queue_full", NULL); return;
    case PLAYER_ERR_MAINTENANCE: web_resp_error(resp, 503, "maintenance", NULL); return;
    case PLAYER_ERR_COOLDOWN:
        web_resp_writer(resp, &j);
        wj_obj_begin(&j);
        wj_kstr(&j, "error", "cooldown");
        wj_kuint(&j, "retry_after_ms", r->retry_after_ms);
        wj_obj_end(&j);
        web_resp_json(resp, 429, &j);
        /* Retry-After has whole seconds: round up so a client that obeys it is never early */
        resp->retry_after_s = r->retry_after_ms / 1000 + (r->retry_after_ms % 1000 ? 1 : 0);
        if (resp->retry_after_s == 0) {
            resp->retry_after_s = 1;
        }
        return;
    }
    web_resp_error(resp, 500, "internal_error", NULL);
}

static bool parse_priority(const char *s, player_priority_t *out)
{
    if (strcmp(s, "high") == 0) {
        *out = PLAYER_PRIORITY_HIGH;
    } else if (strcmp(s, "normal") == 0) {
        *out = PLAYER_PRIORITY_NORMAL;
    } else if (strcmp(s, "low") == 0) {
        *out = PLAYER_PRIORITY_LOW;
    } else {
        return false;
    }
    return true;
}

static void handle_play(const web_backend_t *be, const web_request_t *req, web_response_t *resp)
{
    char body[WEB_JSON_BODY_MAX + 1];
    size_t len;
    if (!web_read_json_body(req, body, &len, resp)) {
        return;
    }
    cJSON *root = web_parse_object(body, len, resp);
    if (!root) {
        return;
    }
    web_field_t f[] = {{"id", NULL}, {"category", NULL}, {"priority", NULL}};
    if (!web_collect_fields(root, f, 3, resp)) {
        goto out;
    }
    for (size_t i = 0; i < 3; i++) {
        if (f[i].item && !cJSON_IsString(f[i].item)) {
            web_resp_error_field(resp, "invalid_type", f[i].name);
            goto out;
        }
    }
    const char *id = f[0].item ? f[0].item->valuestring : NULL;
    const char *category = f[1].item ? f[1].item->valuestring : NULL;
    player_priority_t priority = PLAYER_PRIORITY_NORMAL;
    if ((id == NULL) == (category == NULL)) {
        web_resp_error(resp, 400, "invalid_request", "give exactly one of id or category");
    } else if (f[2].item && !parse_priority(f[2].item->valuestring, &priority)) {
        web_resp_error(resp, 400, "invalid_priority", "high, normal or low");
    } else if (id && !web_name_valid(id, strlen(id), STORAGE_ID_MAX)) {
        web_resp_error(resp, 400, "invalid_id", "^[a-z0-9_-]{1,48}$");
    } else if (category && !web_name_valid(category, strlen(category), STORAGE_CATEGORY_MAX)) {
        web_resp_error(resp, 400, "invalid_category", "^[a-z0-9_-]{1,32}$");
    } else {
        player_result_t r = id ? be->play_id(id, priority) : be->play_category(category, priority);
        answer_play(resp, &r);
    }
out:
    cJSON_Delete(root);
}

static void handle_settings(const web_backend_t *be, const web_request_t *req, web_role_t role,
                            web_response_t *resp)
{
    char body[WEB_JSON_BODY_MAX + 1];
    size_t len;
    if (!web_read_json_body(req, body, &len, resp)) {
        return;
    }
    cJSON *root = web_parse_object(body, len, resp);
    if (!root) {
        return;
    }
    web_field_t f[] = {{"volume", NULL}, {"muted", NULL}, {"bt_keyboard_enabled", NULL}};
    if (!web_collect_fields(root, f, 3, resp)) {
        goto out;
    }
    const cJSON *volume = f[0].item, *muted = f[1].item, *bt = f[2].item;
    if (!volume && !muted && !bt) {
        web_resp_error(resp, 400, "invalid_request", "no settings given");
        goto out;
    }
    if (bt && role != WEB_ROLE_ADMIN) {
        web_resp_error(resp, 403, "forbidden", "bt_keyboard_enabled needs the admin token");
        goto out;
    }
    if (volume && !cJSON_IsNumber(volume)) {
        web_resp_error_field(resp, "invalid_type", "volume");
        goto out;
    }
    if (volume) {
        double v = volume->valuedouble;
        if (!(v >= 0 && v <= 100) || v != (double)(int)v) {
            web_resp_error(resp, 400, "invalid_volume", "integer 0-100");
            goto out;
        }
    }
    if ((muted && !cJSON_IsBool(muted)) || (bt && !cJSON_IsBool(bt))) {
        web_resp_error_field(resp, "invalid_type", (muted && !cJSON_IsBool(muted)) ? "muted" : "bt_keyboard_enabled");
        goto out;
    }

    storage_settings_t s;
    if (be->settings_load(&s) != ESP_OK) {
        ESP_LOGW(TAG, "settings not loaded, saving the current state");
        s.volume_pct = be->get_volume();
        s.muted = be->is_muted();
        s.bt_keyboard_enabled = false;
    }
    if (volume) {
        s.volume_pct = (uint8_t)volume->valuedouble;
        be->set_volume(s.volume_pct);
    }
    if (muted) {
        s.muted = cJSON_IsTrue(muted);
        be->set_muted(s.muted); /* applied before saving: mute must work even if flash fails */
    }
    if (bt) {
        s.bt_keyboard_enabled = cJSON_IsTrue(bt);
    }
    esp_err_t err = be->settings_save(&s);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "settings not saved: %s", esp_err_to_name(err));
        web_resp_error(resp, 500, "storage_error", "applied but not saved");
        goto out;
    }
    web_json_t j;
    web_resp_writer(resp, &j);
    wj_obj_begin(&j);
    wj_kuint(&j, "volume", be->get_volume());
    wj_kbool(&j, "muted", be->is_muted());
    wj_kbool(&j, "bt_keyboard_enabled", s.bt_keyboard_enabled);
    wj_obj_end(&j);
    web_resp_json(resp, 200, &j);
out:
    cJSON_Delete(root);
}

/* ---- routing ---- */

typedef enum {
    EP_STATUS,
    EP_SOUNDS,
    EP_SOUND,
    EP_PLAY,
    EP_STOP,
    EP_SETTINGS,
    EP_OTA,
    EP_BUTTON,
    EP_BUTTON_BINDINGS,
} endpoint_t;

typedef struct {
    const char *path;   /* below WEB_API_PREFIX "/" */
    endpoint_t ep;
    unsigned methods;   /* bit per web_method_t */
    const char *allow;
    web_role_t role;    /* least role; PATCH /settings checks bt_keyboard_enabled itself */
} route_t;

#define M(m) (1u << (m))

static const route_t ROUTES[] = {
    {"status", EP_STATUS, M(WEB_METHOD_GET), "GET", WEB_ROLE_PLAYER},
    {"sounds", EP_SOUNDS, M(WEB_METHOD_GET), "GET", WEB_ROLE_PLAYER},
    {"play", EP_PLAY, M(WEB_METHOD_POST), "POST", WEB_ROLE_PLAYER},
    {"stop", EP_STOP, M(WEB_METHOD_POST), "POST", WEB_ROLE_PLAYER},
    {"settings", EP_SETTINGS, M(WEB_METHOD_PATCH), "PATCH", WEB_ROLE_PLAYER},
    {"ota", EP_OTA, M(WEB_METHOD_POST), "POST", WEB_ROLE_ADMIN},
    {"button", EP_BUTTON, M(WEB_METHOD_GET), "GET", WEB_ROLE_ADMIN},
    {"button/bindings", EP_BUTTON_BINDINGS, M(WEB_METHOD_PATCH), "PATCH", WEB_ROLE_ADMIN},
};
static const route_t SOUND_ROUTE = {"sounds/", EP_SOUND, M(WEB_METHOD_PUT) | M(WEB_METHOD_PATCH) | M(WEB_METHOD_DELETE),
                                    "PUT, PATCH, DELETE", WEB_ROLE_ADMIN};

static const route_t *find_route(const char *rest, size_t len)
{
    for (size_t i = 0; i < sizeof(ROUTES) / sizeof(ROUTES[0]); i++) {
        if (strlen(ROUTES[i].path) == len && memcmp(rest, ROUTES[i].path, len) == 0) {
            return &ROUTES[i];
        }
    }
    size_t n = strlen(SOUND_ROUTE.path);
    if (len >= n && memcmp(rest, SOUND_ROUTE.path, n) == 0) {
        return &SOUND_ROUTE;
    }
    return NULL;
}

void web_api_handle(const web_backend_t *be, const web_request_t *req, web_response_t *resp)
{
    memset(resp, 0, sizeof(*resp));
    const char *uri = req->uri ? req->uri : "";
    size_t path_len = strcspn(uri, "?");
    const char *query = uri[path_len] == '?' ? uri + path_len + 1 : NULL;
    const size_t prefix_len = strlen(WEB_API_PREFIX "/");
    const route_t *route = NULL;
    if (path_len >= prefix_len && strncmp(uri, WEB_API_PREFIX "/", prefix_len) == 0) {
        route = find_route(uri + prefix_len, path_len - prefix_len);
    }
    ESP_LOGD(TAG, "request %d %.*s", (int)req->method, (int)path_len, uri);
    if (!route) {
        web_resp_error(resp, 404, "not_found", NULL);
        return;
    }
    if (req->method >= WEB_METHOD_OTHER || !(route->methods & M(req->method))) {
        web_resp_error(resp, 405, "method_not_allowed", NULL);
        resp->allow = route->allow;
        return;
    }
    web_role_t role = web_api_authenticate(be, req->authorization);
    if (role == WEB_ROLE_NONE) {
        web_resp_error(resp, 401, "unauthorized", NULL);
        resp->www_authenticate = true;
        return;
    }
    if (role < route->role) {
        web_resp_error(resp, 403, "forbidden", NULL);
        return;
    }

    switch (route->ep) {
    case EP_STATUS:
        handle_status(be, role, resp);
        return;
    case EP_SOUNDS:
        web_api_sounds_list(be, resp);
        return;
    case EP_PLAY:
        handle_play(be, req, resp);
        return;
    case EP_STOP: {
        be->stop();
        web_json_t j;
        web_resp_writer(resp, &j);
        wj_obj_begin(&j);
        wj_kstr(&j, "state", "stopped");
        wj_obj_end(&j);
        web_resp_json(resp, 200, &j);
        return;
    }
    case EP_SETTINGS:
        handle_settings(be, req, role, resp);
        return;
    case EP_OTA:
        web_api_ota(be, req, resp);
        return;
    case EP_BUTTON:
        web_api_button_get(be, resp);
        return;
    case EP_BUTTON_BINDINGS:
        web_api_button_patch(be, req, resp);
        return;
    case EP_SOUND: {
        const char *seg = uri + prefix_len + strlen(SOUND_ROUTE.path);
        size_t seg_len = path_len - prefix_len - strlen(SOUND_ROUTE.path);
        /* The raw path segment must already be a valid id: no decoding, so "..", "%2e" or "/" never pass. */
        if (!web_name_valid(seg, seg_len, STORAGE_ID_MAX)) {
            web_resp_error(resp, 400, "invalid_id", "^[a-z0-9_-]{1,48}$");
            return;
        }
        char id[STORAGE_ID_MAX + 1];
        memcpy(id, seg, seg_len);
        id[seg_len] = '\0';
        if (req->method == WEB_METHOD_PUT) {
            web_api_sound_put(be, req, id, query, resp);
        } else if (req->method == WEB_METHOD_PATCH) {
            web_api_sound_patch(be, req, id, resp);
        } else {
            web_api_sound_delete(be, id, resp);
        }
        return;
    }
    }
    web_resp_error(resp, 500, "internal_error", NULL);
}
