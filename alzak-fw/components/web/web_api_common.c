/*
 * REST API v1 core helpers shared by the endpoints: JSON answers, id validation,
 * Bearer tokens and strict parsing of small JSON request bodies.
 */
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "cJSON.h"
#include "esp_log.h"
#include "web_api_priv.h"

static const char *TAG = "web_api";

/* ---- responses ---- */

void web_resp_writer(web_response_t *resp, web_json_t *j)
{
    wj_init(j, resp->inline_body, sizeof(resp->inline_body));
}

void web_resp_json(web_response_t *resp, int status, web_json_t *j)
{
    char *old_heap = resp->heap_body;
    resp->heap_body = NULL;
    if (old_heap != j->buf) {
        free(old_heap);
    }
    if (j->failed) {
        static const char oom[] = "{\"error\":\"internal_error\",\"detail\":\"out of memory\"}";
        wj_discard(j);
        memcpy(resp->inline_body, oom, sizeof(oom));
        resp->body_len = sizeof(oom) - 1;
        resp->status = 500;
        return;
    }
    resp->status = status;
    resp->body_len = j->len;
    resp->heap_body = wj_on_heap(j) ? j->buf : NULL;
}

void web_resp_error(web_response_t *resp, int status, const char *code, const char *detail)
{
    web_json_t j;
    web_resp_writer(resp, &j);
    wj_obj_begin(&j);
    wj_kstr(&j, "error", code);
    if (detail) {
        wj_kstr(&j, "detail", detail);
    }
    wj_obj_end(&j);
    web_resp_json(resp, status, &j);
}

/* Field names come from the client: echo only short plain names. */
static bool plain_name(const char *s)
{
    size_t n = 0;
    for (; s && s[n]; n++) {
        char c = s[n];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok || n >= 32) {
            return false;
        }
    }
    return n > 0;
}

void web_resp_error_field(web_response_t *resp, const char *code, const char *field)
{
    web_json_t j;
    web_resp_writer(resp, &j);
    wj_obj_begin(&j);
    wj_kstr(&j, "error", code);
    if (plain_name(field)) {
        wj_kstr(&j, "field", field);
    }
    wj_obj_end(&j);
    web_resp_json(resp, 400, &j);
}

const char *web_response_body(const web_response_t *resp)
{
    if (resp->body_len == 0) {
        return NULL;
    }
    return resp->heap_body ? resp->heap_body : resp->inline_body;
}

void web_response_free(web_response_t *resp)
{
    free(resp->heap_body);
    resp->heap_body = NULL;
    resp->body_len = 0;
}

bool web_name_valid(const char *s, size_t len, size_t max)
{
    if (!s || len == 0 || len > max) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            return false;
        }
    }
    return true;
}

void web_json_sound(web_json_t *j, const storage_sound_t *sound)
{
    wj_obj_begin(j);
    wj_kstr(j, "id", sound->id);
    wj_kstr(j, "title", sound->title);
    wj_kstr(j, "category", sound->category);
    wj_kuint(j, "size_bytes", sound->size_bytes);
    wj_obj_end(j);
}

/* ---- tokens ---- */

static void wipe(void *p, size_t n)
{
    volatile unsigned char *v = p;
    while (n--) {
        *v++ = 0;
    }
}

/* Runs over the whole buffer whatever the content, so the time does not reveal matching prefixes. */
static bool token_matches(const char *given, size_t given_len, const char *secret)
{
    size_t secret_len = strnlen(secret, STORAGE_SECRET_MAX);
    unsigned diff = (unsigned)(given_len ^ secret_len);
    for (size_t i = 0; i < STORAGE_SECRET_MAX; i++) {
        unsigned char a = i < given_len ? (unsigned char)given[i] : 0;
        unsigned char b = i < secret_len ? (unsigned char)secret[i] : 0;
        diff |= (unsigned)(a ^ b);
    }
    return diff == 0 && secret_len > 0;
}

static bool check_secret(const web_backend_t *be, storage_secret_t which, const char *token, size_t len)
{
    char secret[STORAGE_SECRET_MAX + 1];
    bool match = false;
    if (be->secret_get(which, secret, sizeof(secret)) == ESP_OK) {
        secret[STORAGE_SECRET_MAX] = '\0';
        match = token_matches(token, len, secret);
    } else {
        ESP_LOGE(TAG, "cannot read API token %d", (int)which);
    }
    wipe(secret, sizeof(secret));
    return match;
}

web_role_t web_api_authenticate(const web_backend_t *be, const char *h)
{
    if (!h) {
        return WEB_ROLE_NONE;
    }
    while (*h == ' ' || *h == '\t') {
        h++;
    }
    if (strncasecmp(h, "Bearer", 6) != 0 || (h[6] != ' ' && h[6] != '\t')) {
        return WEB_ROLE_NONE;
    }
    h += 6;
    while (*h == ' ' || *h == '\t') {
        h++;
    }
    size_t len = strnlen(h, STORAGE_SECRET_MAX + 2);
    while (len > 0 && (h[len - 1] == ' ' || h[len - 1] == '\t')) {
        len--;
    }
    if (len == 0 || len > STORAGE_SECRET_MAX) {
        return WEB_ROLE_NONE;
    }
    /* Check both tokens every time: the duration must not tell which one was tried. */
    bool admin = check_secret(be, STORAGE_SECRET_ADMIN_TOKEN, h, len);
    bool player = check_secret(be, STORAGE_SECRET_PLAYER_TOKEN, h, len);
    return admin ? WEB_ROLE_ADMIN : (player ? WEB_ROLE_PLAYER : WEB_ROLE_NONE);
}

/* ---- JSON request bodies ---- */

bool web_read_json_body(const web_request_t *req, char *buf, size_t *len, web_response_t *resp)
{
    *len = 0;
    buf[0] = '\0';
    if (req->content_length <= 0) {
        return true; /* no body: rejected as invalid_json by the parser */
    }
    if (req->content_length > WEB_JSON_BODY_MAX) {
        web_resp_error(resp, 400, "body_too_large", "at most 512 bytes");
        return false;
    }
    size_t want = (size_t)req->content_length;
    while (*len < want) {
        int n = req->recv ? req->recv(req->recv_ctx, buf + *len, want - *len) : -1;
        if (n <= 0 || (size_t)n > want - *len) {
            web_resp_error(resp, 400, "body_incomplete", NULL);
            resp->close_connection = true;
            return false;
        }
        *len += (size_t)n;
    }
    buf[*len] = '\0';
    return true;
}

/* cJSON recurses once per nesting level: refuse deep input before it can exhaust the task stack. */
static bool json_depth_ok(const char *s, size_t len, int max_depth)
{
    int depth = 0;
    bool in_string = false, escaped = false;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                in_string = false;
            }
        } else if (c == '"') {
            in_string = true;
        } else if (c == '{' || c == '[') {
            if (++depth > max_depth) {
                return false;
            }
        } else if (c == '}' || c == ']') {
            depth--;
        }
    }
    return true;
}

cJSON *web_parse_object(const char *buf, size_t len, web_response_t *resp)
{
    cJSON *root = NULL;
    const char *end = NULL;
    if (len > 0 && json_depth_ok(buf, len, 2)) {
        root = cJSON_ParseWithLengthOpts(buf, len, &end, false);
    }
    if (root && cJSON_IsObject(root) && end) {
        while (end < buf + len && (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n')) {
            end++;
        }
        if (end == buf + len) {
            return root;
        }
    }
    cJSON_Delete(root);
    web_resp_error(resp, 400, "invalid_json", "expected one JSON object");
    return NULL;
}

/* Assigns each member to the field of that name; unknown or repeated members are a 400. */
bool web_collect_fields(const cJSON *obj, web_field_t *fields, size_t n, web_response_t *resp)
{
    for (const cJSON *it = obj->child; it; it = it->next) {
        web_field_t *f = NULL;
        for (size_t i = 0; i < n && it->string; i++) {
            if (strcmp(it->string, fields[i].name) == 0) {
                f = &fields[i];
                break;
            }
        }
        if (!f) {
            web_resp_error_field(resp, "unknown_field", it->string);
            return false;
        }
        if (f->item) {
            web_resp_error_field(resp, "duplicate_field", f->name);
            return false;
        }
        f->item = it;
    }
    return true;
}
