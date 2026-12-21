/*
 * HTTP glue: esp_http_server on port 80, the REST API core (web_api.c) wired to the real
 * player, storage, network and audio engine, and the embedded Czech web UI (web_ui.c).
 * The server runs one task, so handlers never block on playback (the player queues and returns).
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "audio_engine.h"
#include "bt_hid.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "fw_update.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "network.h"
#include "player.h"
#include "sdkconfig.h"
#include "storage.h"
#include "web.h"
#include "web_api.h"
#include "web_ui.h"

/* Uploads run the MP3 validator in this task (see Kconfig ALZAK_WEB_TASK_STACK). */
#define WEB_TASK_STACK       CONFIG_ALZAK_WEB_TASK_STACK
#define WEB_API_HANDLERS     5    /* one per method below WEB_API_PREFIX */
#define WEB_OTHER_HANDLERS   4    /* 2 for the setup page (network) + spare */
#define WEB_AUTH_HDR_MAX     96   /* "Bearer " + a 64-character token fits; longer is never valid */
#define WEB_CTYPE_HDR_MAX    64

static const char *TAG = "web";
static httpd_handle_t s_server;

/* ---- the real backend ---- */

static size_t real_sound_count(void)
{
    storage_sound_t one;
    size_t total = 0;
    (void)storage_sound_list(&one, 1, &total);
    return total;
}

static const char *real_version(void)
{
    return esp_app_get_description()->version;
}

static void real_heap_info(web_heap_info_t *out)
{
    out->free_bytes = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_8BIT);
    out->min_free_bytes = (uint32_t)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
    out->largest_block = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
}

static uint32_t real_uptime_s(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000000);
}

/* Firmware update: the player stops and refuses requests while the flash is written. */
static void real_set_maintenance(bool on)
{
    player_set_maintenance(on);
    if (on) {
        audio_engine_stop(); /* also a console test clip, which bypasses the player */
    }
}

#define RESTART_DELAY_US (1500 * 1000) /* the answer reaches the client first */

static void restart_cb(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "restarting into the new firmware");
    esp_restart();
}

static void real_restart_soon(void)
{
    static esp_timer_handle_t timer;
    const esp_timer_create_args_t args = {.callback = restart_cb, .name = "restart"};
    if (timer == NULL && esp_timer_create(&args, &timer) != ESP_OK) {
        esp_restart(); /* no timer: restart now, the client sees a closed connection */
    }
    esp_timer_start_once(timer, RESTART_DELAY_US);
}

/* Bluetooth button mapping, through main/ble_actions.c (set before web_start, read by the server task) */
static web_button_hooks_t s_button_hooks;

void web_set_button_hooks(const web_button_hooks_t *hooks)
{
    if (hooks != NULL) {
        s_button_hooks = *hooks;
    }
}

static bool real_button_available(void)
{
    return bt_hid_get_state() != BT_HID_STATE_UNAVAILABLE && s_button_hooks.get != NULL &&
           s_button_hooks.set != NULL;
}

static void real_button_map_get(storage_btn_binding_t out[STORAGE_BTN_EVENTS])
{
    if (s_button_hooks.get != NULL) {
        s_button_hooks.get(out);
    } else {
        memset(out, 0, sizeof(storage_btn_binding_t) * STORAGE_BTN_EVENTS);
    }
}

static esp_err_t real_button_map_set(const storage_btn_binding_t map[STORAGE_BTN_EVENTS])
{
    return s_button_hooks.set != NULL ? s_button_hooks.set(map) : ESP_ERR_NOT_SUPPORTED;
}

static esp_err_t real_sound_update(const char *id, const char *new_id, const char *title, const char *category)
{
    const esp_err_t err = storage_sound_update(id, new_id, title, category);
    if (err == ESP_OK && new_id != NULL && strcmp(id, new_id) != 0 && s_button_hooks.sound_renamed != NULL) {
        s_button_hooks.sound_renamed(id, new_id);
    }
    return err;
}

static const web_backend_t s_backend = {
    .play_id = player_play_id,
    .play_category = player_play_category,
    .stop = player_stop,
    .set_muted = player_set_muted,
    .is_muted = player_is_muted,
    .sound_in_use = player_sound_in_use,
    .player_info = player_get_info,
    .set_volume = audio_engine_set_volume,
    .get_volume = audio_engine_get_volume,
    .engine_stats = audio_engine_get_stats,
    .secret_get = storage_secret_get,
    .settings_load = storage_settings_load,
    .settings_save = storage_settings_save,
    .sounds_available = storage_sounds_available,
    .sound_count = real_sound_count,
    .sound_ids = storage_sound_ids,
    .sound_get = storage_sound_get,
    .categories = storage_categories,
    .fs_info = storage_fs_info,
    .sound_delete = storage_sound_delete,
    .sound_update = real_sound_update,
    .upload_begin = storage_upload_begin,
    .upload_write = storage_upload_write,
    .upload_commit = storage_upload_commit,
    .upload_abort = storage_upload_abort,
    .network_status = network_get_status,
    .version = real_version,
    .heap_info = real_heap_info,
    .uptime_s = real_uptime_s,
    .firmware_info = fw_update_info,
    .ota_begin = fw_update_begin,
    .ota_write = fw_update_write,
    .ota_finish = fw_update_finish,
    .ota_abort = fw_update_abort,
    .ota_reject_reason = fw_update_last_reason,
    .set_maintenance = real_set_maintenance,
    .restart_soon = real_restart_soon,
    .button_available = real_button_available,
    .button_info = bt_hid_button_info,
    .button_map_get = real_button_map_get,
    .button_map_set = real_button_map_set,
};

/* ---- request and response ---- */

static const char *status_line(int status)
{
    switch (status) {
    case 200: return "200 OK";
    case 201: return "201 Created";
    case 202: return "202 Accepted";
    case 204: return "204 No Content";
    case 400: return "400 Bad Request";
    case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 405: return "405 Method Not Allowed";
    case 409: return "409 Conflict";
    case 411: return "411 Length Required";
    case 415: return "415 Unsupported Media Type";
    case 429: return "429 Too Many Requests";
    case 501: return "501 Not Implemented";
    case 503: return "503 Service Unavailable";
    case 507: return "507 Insufficient Storage";
    default:  return "500 Internal Server Error";
    }
}

static web_method_t map_method(int method)
{
    switch (method) {
    case HTTP_GET:    return WEB_METHOD_GET;
    case HTTP_POST:   return WEB_METHOD_POST;
    case HTTP_PUT:    return WEB_METHOD_PUT;
    case HTTP_PATCH:  return WEB_METHOD_PATCH;
    case HTTP_DELETE: return WEB_METHOD_DELETE;
    default:          return WEB_METHOD_OTHER;
    }
}

/* NULL when missing; "" when too long for buf (never a valid token or content type). */
static const char *get_header(httpd_req_t *req, const char *name, char *buf, size_t size)
{
    size_t len = httpd_req_get_hdr_value_len(req, name);
    if (len == 0) {
        return NULL;
    }
    if (len >= size || httpd_req_get_hdr_value_str(req, name, buf, size) != ESP_OK) {
        buf[0] = '\0';
    }
    return buf;
}

static int recv_body(void *ctx, char *buf, size_t len)
{
    httpd_req_t *req = ctx;
    for (int timeouts = 0;; timeouts++) {
        int n = httpd_req_recv(req, buf, len);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && timeouts < 1) {
            continue; /* one more wait of recv_wait_timeout for a slow client */
        }
        return n;
    }
}

static esp_err_t send_response(httpd_req_t *req, const web_response_t *resp)
{
    char retry_after[12];
    httpd_resp_set_status(req, status_line(resp->status));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (resp->retry_after_s > 0) {
        snprintf(retry_after, sizeof(retry_after), "%" PRIu32, resp->retry_after_s);
        httpd_resp_set_hdr(req, "Retry-After", retry_after);
    }
    if (resp->www_authenticate) {
        httpd_resp_set_hdr(req, "WWW-Authenticate", "Bearer");
    }
    if (resp->allow) {
        httpd_resp_set_hdr(req, "Allow", resp->allow);
    }
    const char *body = web_response_body(resp);
    return httpd_resp_send(req, body, body ? (ssize_t)resp->body_len : 0);
}

static esp_err_t api_handler(httpd_req_t *req)
{
    char auth[WEB_AUTH_HDR_MAX];
    char ctype[WEB_CTYPE_HDR_MAX];
    web_request_t r = {
        .method = map_method(req->method),
        .uri = req->uri,
        .authorization = get_header(req, "Authorization", auth, sizeof(auth)),
        .content_type = get_header(req, "Content-Type", ctype, sizeof(ctype)),
        .content_length = httpd_req_get_hdr_value_len(req, "Content-Length") > 0 ? (int64_t)req->content_len : -1,
        .recv = recv_body,
        .recv_ctx = req,
    };
    web_response_t resp;
    web_api_handle(&s_backend, &r, &resp);
    volatile char *wipe = auth; /* the token does not outlive the request (volatile: not optimised away) */
    for (size_t i = 0; i < sizeof(auth); i++) {
        wipe[i] = 0;
    }
    esp_err_t err = send_response(req, &resp);
    bool close = resp.close_connection;
    web_response_free(&resp);
    if (r.method == WEB_METHOD_PUT) {
        /* uploads are the deepest path (storage, MP3 validator): record the stack margin */
        ESP_LOGI(TAG, "stack never used by the HTTP task: %u bytes", (unsigned)uxTaskGetStackHighWaterMark(NULL));
    }
    /* ESP_FAIL makes httpd close the socket: the body was cut off or the answer did not go out */
    return (close || err != ESP_OK) ? ESP_FAIL : ESP_OK;
}

/* ---- server ---- */

esp_err_t web_start(void)
{
    if (s_server) {
        return ESP_ERR_INVALID_STATE;
    }
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 80;
    cfg.stack_size = WEB_TASK_STACK;
    cfg.max_uri_handlers = (uint16_t)(WEB_API_HANDLERS + web_ui_asset_count + WEB_OTHER_HANDLERS);
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    cfg.lru_purge_enable = true; /* a new client may replace the least recently used connection */

    httpd_handle_t server = NULL;
    esp_err_t err = httpd_start(&server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "HTTP server not started: %s", esp_err_to_name(err));
        return err;
    }
    err = web_ui_register(server);
    static const httpd_method_t api_methods[] = {HTTP_GET, HTTP_POST, HTTP_PUT, HTTP_PATCH, HTTP_DELETE};
    _Static_assert(sizeof(api_methods) / sizeof(api_methods[0]) == WEB_API_HANDLERS, "one handler per method");
    for (size_t i = 0; err == ESP_OK && i < sizeof(api_methods) / sizeof(api_methods[0]); i++) {
        const httpd_uri_t api_uri = {.uri = WEB_API_PREFIX "/*", .method = api_methods[i], .handler = api_handler};
        err = httpd_register_uri_handler(server, &api_uri);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "handlers not registered: %s", esp_err_to_name(err));
        httpd_stop(server);
        return err;
    }
    s_server = server;

    err = network_register_http(server);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "setup page not registered: %s", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "HTTP server on port %d, API under %s", cfg.server_port, WEB_API_PREFIX);
    return ESP_OK;
}

httpd_handle_t web_server(void)
{
    return s_server;
}
