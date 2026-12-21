#pragma once

/* Helpers shared by web_api.c and web_api_sounds.c (private to the web component). */

#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"
#include "web_api.h"
#include "web_json.h"

/** {"error":code} or {"error":code,"detail":detail} with the given status. */
void web_resp_error(web_response_t *resp, int status, const char *code, const char *detail);

/** 400 {"error":code,"field":field}; the field name is echoed only if it is short and plain. */
void web_resp_error_field(web_response_t *resp, const char *code, const char *field);

/** Takes the output of a writer started with wj_init(j, resp->inline_body, ...). */
void web_resp_json(web_response_t *resp, int status, web_json_t *j);

/** Starts a writer on the response's inline buffer. */
void web_resp_writer(web_response_t *resp, web_json_t *j);

/** True if s[0..len) matches ^[a-z0-9_-]{1,max}$ (sound ids and categories). */
bool web_name_valid(const char *s, size_t len, size_t max);

/** {"id","title","category","size_bytes"} */
void web_json_sound(web_json_t *j, const storage_sound_t *sound);

/* ---- small JSON request bodies (web_api_common.c) ---- */

/**
 * Reads the whole body (at most WEB_JSON_BODY_MAX bytes) into buf[WEB_JSON_BODY_MAX + 1] and
 * NUL-terminates it. A missing body gives len 0. False with resp filled on error.
 */
bool web_read_json_body(const web_request_t *req, char *buf, size_t *len, web_response_t *resp);

/** Parses exactly one JSON object (shallow nesting only). NULL with a 400 in resp otherwise. */
cJSON *web_parse_object(const char *buf, size_t len, web_response_t *resp);

typedef struct {
    const char *name;
    const cJSON *item; /* set by web_collect_fields(), NULL if the member is absent */
} web_field_t;

/** Assigns each member to the field of that name; an unknown or repeated member is a 400. */
bool web_collect_fields(const cJSON *obj, web_field_t *fields, size_t n, web_response_t *resp);

/* Endpoints in web_api_sounds.c; the caller has checked the route, method and token. */
void web_api_sounds_list(const web_backend_t *be, web_response_t *resp);
void web_api_sound_put(const web_backend_t *be, const web_request_t *req, const char *id,
                       const char *query, web_response_t *resp);
void web_api_sound_delete(const web_backend_t *be, const char *id, web_response_t *resp);
/* PATCH /sounds/{id} {"id","title","category"}: any of them, without a new upload */
void web_api_sound_patch(const web_backend_t *be, const web_request_t *req, const char *id, web_response_t *resp);

/* POST /ota in web_api_ota.c; the caller has checked the route, method and admin token. */
void web_api_ota(const web_backend_t *be, const web_request_t *req, web_response_t *resp);

/* GET /button and PATCH /button/bindings in web_api_button.c; route, method and admin token checked. */
void web_api_button_get(const web_backend_t *be, web_response_t *resp);
void web_api_button_patch(const web_backend_t *be, const web_request_t *req, web_response_t *resp);
