#pragma once

/*
 * Transport-independent core of REST API v1 (plan §6). web.c turns each HTTP request into a
 * web_request_t, calls web_api_handle() and sends the web_response_t back. The core reaches the
 * rest of the firmware only through web_backend_t, so tests drive it with fakes (no httpd, no Wi-Fi).
 *
 * Every error answer is JSON {"error":"<stable code>", ...}. Codes: invalid_json, invalid_request,
 * unknown_field, duplicate_field, invalid_type, invalid_id, invalid_category, invalid_title,
 * invalid_priority, invalid_volume, invalid_query, body_too_large, empty_body, body_incomplete,
 * unauthorized, forbidden, not_found, method_not_allowed, muted, busy, length_required,
 * unsupported_format, duplicate, cooldown, queue_full, maintenance, storage_unavailable,
 * insufficient_storage, library_full, storage_error, internal_error, not_implemented, invalid_image,
 * id_taken.
 *
 * Not thread-safe: call it from one task (the HTTP server task).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "audio_engine.h"
#include "bt_hid.h"
#include "esp_err.h"
#include "fw_update.h"
#include "network.h"
#include "player.h"
#include "storage.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WEB_API_PREFIX      "/api/v1"
#define WEB_JSON_BODY_MAX   512  /* largest accepted JSON request body, bytes */
#define WEB_UPLOAD_CHUNK    2048 /* heap buffer that streams an upload into storage */
#define WEB_INLINE_BODY_MAX 192  /* answers up to this size need no heap */

typedef enum {
    WEB_METHOD_GET,
    WEB_METHOD_POST,
    WEB_METHOD_PUT,
    WEB_METHOD_PATCH,
    WEB_METHOD_DELETE,
    WEB_METHOD_OTHER,
} web_method_t;

typedef enum {
    WEB_ROLE_NONE,   /* no or unknown token */
    WEB_ROLE_PLAYER, /* status, sounds, play, stop, volume and mute */
    WEB_ROLE_ADMIN,  /* everything */
} web_role_t;

typedef struct {
    uint32_t free_bytes;
    uint32_t min_free_bytes;
    uint32_t largest_block;
} web_heap_info_t;

/** What the API needs from the firmware. web.c wires the real components, tests pass fakes. */
typedef struct {
    /* player */
    player_result_t (*play_id)(const char *id, player_priority_t priority);
    player_result_t (*play_category)(const char *category, player_priority_t priority);
    void (*stop)(void);
    void (*set_muted)(bool muted);
    bool (*is_muted)(void);
    bool (*sound_in_use)(const char *id);
    void (*player_info)(player_info_t *out);
    /* audio engine */
    void (*set_volume)(uint8_t volume_pct);
    uint8_t (*get_volume)(void);
    void (*engine_stats)(audio_engine_stats_t *out);
    /* storage */
    esp_err_t (*secret_get)(storage_secret_t which, char *out, size_t out_len);
    esp_err_t (*settings_load)(storage_settings_t *out);
    esp_err_t (*settings_save)(const storage_settings_t *settings);
    bool (*sounds_available)(void);
    size_t (*sound_count)(void);
    size_t (*sound_ids)(const char *category, char (*ids)[STORAGE_ID_MAX + 1], size_t max);
    esp_err_t (*sound_get)(const char *id, storage_sound_t *out);
    size_t (*categories)(char (*out)[STORAGE_CATEGORY_MAX + 1], size_t max);
    esp_err_t (*fs_info)(size_t *total_bytes, size_t *used_bytes);
    esp_err_t (*sound_delete)(const char *id);
    /* storage_sound_update(); the real one also moves the button actions to a new id */
    esp_err_t (*sound_update)(const char *id, const char *new_id, const char *title, const char *category);
    esp_err_t (*upload_begin)(const char *id, const char *title, const char *category,
                              size_t expected_bytes, storage_upload_t **out);
    esp_err_t (*upload_write)(storage_upload_t *upload, const void *data, size_t len);
    esp_err_t (*upload_commit)(storage_upload_t *upload);
    void (*upload_abort)(storage_upload_t *upload);
    /* network */
    void (*network_status)(network_status_t *out);
    /* system */
    const char *(*version)(void);
    void (*heap_info)(web_heap_info_t *out);
    uint32_t (*uptime_s)(void);
    /* firmware update (fw_update, plan M3) */
    void (*firmware_info)(fw_update_info_t *out);
    esp_err_t (*ota_begin)(size_t image_len, fw_update_t **out);
    esp_err_t (*ota_write)(fw_update_t *update, const void *data, size_t len);
    esp_err_t (*ota_finish)(fw_update_t *update, char *version, size_t version_len);
    void (*ota_abort)(fw_update_t *update);
    const char *(*ota_reject_reason)(void);
    void (*set_maintenance)(bool on); /* player refuses requests, playback stops */
    void (*restart_soon)(void);       /* after the answer went out */
    /* Bluetooth button (plan M2a): GET /button, PATCH /button/bindings */
    bool (*button_available)(void);   /* built with Bluetooth and the mapping is reachable */
    void (*button_info)(bt_button_info_t *out);
    void (*button_map_get)(storage_btn_binding_t out[STORAGE_BTN_EVENTS]); /* defaults when none saved */
    esp_err_t (*button_map_set)(const storage_btn_binding_t map[STORAGE_BTN_EVENTS]);
} web_backend_t;

/** Reads the next part of the request body: > 0 bytes read, 0 connection closed, < 0 error. */
typedef int (*web_recv_fn)(void *ctx, char *buf, size_t len);

typedef struct {
    web_method_t method;
    const char *uri;            /* path with optional query, e.g. "/api/v1/sounds/tiket?title=Tiket" */
    const char *authorization;  /* Authorization header, NULL when missing */
    const char *content_type;   /* Content-Type header, NULL when missing */
    int64_t content_length;     /* Content-Length, -1 when the header is missing */
    web_recv_fn recv;           /* body reader; may be NULL when there is no body */
    void *recv_ctx;
} web_request_t;

/**
 * The answer; the body is always JSON. No field points into the struct itself, so it may be
 * moved by value, but web_response_free() must run exactly once.
 */
typedef struct {
    int status;               /* HTTP status code */
    uint32_t retry_after_s;   /* > 0: send a Retry-After header */
    bool www_authenticate;    /* 401: send WWW-Authenticate: Bearer */
    bool close_connection;    /* the body could not be read to the end: drop the connection */
    const char *allow;        /* 405: value of the Allow header (static string) */
    size_t body_len;          /* 0: no body (204) */
    char *heap_body;          /* body that did not fit inline, NULL otherwise */
    char inline_body[WEB_INLINE_BODY_MAX];
} web_response_t;

/**
 * Routes and answers one request below WEB_API_PREFIX. Never waits for playback.
 * resp is overwritten: free the previous answer in it first.
 */
void web_api_handle(const web_backend_t *backend, const web_request_t *req, web_response_t *resp);

/**
 * Checks "Authorization: Bearer <token>" against the stored player and admin tokens with a
 * constant-time comparison. NULL, another scheme or an unknown token give WEB_ROLE_NONE.
 */
web_role_t web_api_authenticate(const web_backend_t *backend, const char *authorization);

/** The NUL-terminated JSON body, or NULL when there is none. */
const char *web_response_body(const web_response_t *resp);

void web_response_free(web_response_t *resp);

#ifdef __cplusplus
}
#endif
