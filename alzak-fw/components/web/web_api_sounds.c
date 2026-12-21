/*
 * REST API v1: the sound library (GET /sounds, PUT, PATCH and DELETE /sounds/{id}).
 * Uploads stream through one WEB_UPLOAD_CHUNK heap buffer into the storage upload API,
 * which writes a temporary file and replaces the old version only after validation.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "esp_log.h"
#include "web_api_priv.h"

static const char *TAG = "web_api";

static esp_err_t get_sound(const web_backend_t *be, const char *id, storage_sound_t *out)
{
    esp_err_t err = be->sound_get(id, out);
    out->id[STORAGE_ID_MAX] = '\0';
    out->title[STORAGE_TITLE_MAX] = '\0';
    out->category[STORAGE_CATEGORY_MAX] = '\0';
    return err;
}

void web_api_sounds_list(const web_backend_t *be, web_response_t *resp)
{
    if (!be->sounds_available()) {
        web_resp_error(resp, 503, "storage_unavailable", NULL);
        return;
    }
    char (*ids)[STORAGE_ID_MAX + 1] = malloc(STORAGE_MAX_SOUNDS * sizeof(*ids));
    char (*cats)[STORAGE_CATEGORY_MAX + 1] = malloc(STORAGE_MAX_SOUNDS * sizeof(*cats));
    if (!ids || !cats) {
        free(ids);
        free(cats);
        web_resp_error(resp, 500, "internal_error", "out of memory");
        return;
    }
    size_t n = be->sound_ids(NULL, ids, STORAGE_MAX_SOUNDS);
    size_t nc = be->categories(cats, STORAGE_MAX_SOUNDS);
    n = n > STORAGE_MAX_SOUNDS ? STORAGE_MAX_SOUNDS : n;
    nc = nc > STORAGE_MAX_SOUNDS ? STORAGE_MAX_SOUNDS : nc;

    web_json_t j;
    web_resp_writer(resp, &j);
    wj_reserve(&j, 32 + n * 128 + nc * 40); /* one allocation for typical titles */
    wj_obj_begin(&j);
    wj_key(&j, "sounds");
    wj_arr_begin(&j);
    for (size_t i = 0; i < n; i++) {
        storage_sound_t sound;
        ids[i][STORAGE_ID_MAX] = '\0';
        if (get_sound(be, ids[i], &sound) == ESP_OK) { /* skips a sound deleted meanwhile */
            web_json_sound(&j, &sound);
        }
    }
    wj_arr_end(&j);
    wj_key(&j, "categories");
    wj_arr_begin(&j);
    for (size_t i = 0; i < nc; i++) {
        cats[i][STORAGE_CATEGORY_MAX] = '\0';
        wj_str(&j, cats[i]);
    }
    wj_arr_end(&j);
    wj_obj_end(&j);
    free(ids);
    free(cats);
    web_resp_json(resp, 200, &j);
}

/* ---- PUT /sounds/{id} ---- */

typedef struct {
    char title[STORAGE_TITLE_MAX + 1];
    char category[STORAGE_CATEGORY_MAX + 1];
    bool has_title;
    bool has_category;
} upload_meta_t;

static int hex_value(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/* Percent-decodes s[0..len) into out ('+' is a space). False on a bad escape, a NUL byte or overflow. */
static bool url_decode(const char *s, size_t len, char *out, size_t out_size)
{
    size_t o = 0;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            if (i + 2 >= len) {
                return false;
            }
            int hi = hex_value(s[i + 1]), lo = hex_value(s[i + 2]);
            if (hi < 0 || lo < 0 || (hi == 0 && lo == 0)) {
                return false;
            }
            c = (char)(hi * 16 + lo);
            i += 2;
        }
        if (o + 1 >= out_size) {
            return false;
        }
        out[o++] = c;
    }
    out[o] = '\0';
    return true;
}

/* Valid UTF-8 without control characters (C0, DEL, C1): it ends up in JSON and on the web page. */
static bool text_valid(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t c = *p;
        if (c < 0x20 || c == 0x7f) {
            return false;
        }
        if (c < 0x80) {
            p++;
            continue;
        }
        int n;
        uint32_t min;
        if ((c & 0xe0) == 0xc0) {
            n = 1;
            min = 0x80;
            c &= 0x1f;
        } else if ((c & 0xf0) == 0xe0) {
            n = 2;
            min = 0x800;
            c &= 0x0f;
        } else if ((c & 0xf8) == 0xf0) {
            n = 3;
            min = 0x10000;
            c &= 0x07;
        } else {
            return false;
        }
        for (int k = 1; k <= n; k++) { /* stops at the NUL: it is not a continuation byte */
            if ((p[k] & 0xc0) != 0x80) {
                return false;
            }
            c = (c << 6) | (p[k] & 0x3f);
        }
        if (c < min || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff) || c <= 0x9f) {
            return false;
        }
        p += n + 1;
    }
    return true;
}

static bool parse_query(const char *q, upload_meta_t *m, web_response_t *resp)
{
    memset(m, 0, sizeof(*m));
    while (q && *q) {
        size_t n = strcspn(q, "&");
        const char *eq = memchr(q, '=', n);
        size_t key_len = eq ? (size_t)(eq - q) : n;
        const char *value = eq ? eq + 1 : q + n;
        size_t value_len = eq ? n - key_len - 1 : 0;
        if (n == 0) {
            /* empty pair, e.g. a trailing '&' */
        } else if (key_len == 5 && memcmp(q, "title", 5) == 0) {
            if (m->has_title || !url_decode(value, value_len, m->title, sizeof(m->title)) || !m->title[0] ||
                !text_valid(m->title)) {
                web_resp_error(resp, 400, "invalid_title", "UTF-8 text of 1-64 bytes, given once");
                return false;
            }
            m->has_title = true;
        } else if (key_len == 8 && memcmp(q, "category", 8) == 0) {
            if (m->has_category || !url_decode(value, value_len, m->category, sizeof(m->category)) ||
                !web_name_valid(m->category, strlen(m->category), STORAGE_CATEGORY_MAX)) {
                web_resp_error(resp, 400, "invalid_category", "^[a-z0-9_-]{1,32}$, given once");
                return false;
            }
            m->has_category = true;
        } else {
            web_resp_error(resp, 400, "invalid_query", "only title and category");
            return false;
        }
        q += n;
        if (*q == '&') {
            q++;
        }
    }
    return true;
}

static bool is_audio_mpeg(const char *ct)
{
    if (!ct) {
        return false;
    }
    while (*ct == ' ' || *ct == '\t') {
        ct++;
    }
    if (strncasecmp(ct, "audio/mpeg", 10) != 0) {
        return false;
    }
    ct += 10;
    while (*ct == ' ' || *ct == '\t') {
        ct++;
    }
    return *ct == '\0' || *ct == ';';
}

/* Errors shared by begin and commit; returns false if err is none of them. */
static bool answer_storage_error(const web_backend_t *be, esp_err_t err, web_response_t *resp)
{
    switch (err) {
    case ESP_ERR_NO_MEM:
        web_resp_error(resp, 507, "insufficient_storage", "the file does not fit");
        return true;
    case ESP_ERR_INVALID_SIZE:
        web_resp_error(resp, 507, "library_full", "delete a sound first");
        return true;
    case ESP_ERR_INVALID_STATE:
        if (!be->sounds_available()) {
            web_resp_error(resp, 503, "storage_unavailable", NULL);
        } else {
            web_resp_error(resp, 409, "busy", "another upload is running");
        }
        return true;
    default:
        return false;
    }
}

static void answer_begin_error(const web_backend_t *be, esp_err_t err, web_response_t *resp)
{
    if (err == ESP_ERR_INVALID_ARG) {
        web_resp_error(resp, 400, "invalid_request", "id, title or category rejected");
    } else if (!answer_storage_error(be, err, resp)) {
        ESP_LOGE(TAG, "upload not started: %s", esp_err_to_name(err));
        web_resp_error(resp, 500, "storage_error", NULL);
    }
}

static void answer_commit_error(const web_backend_t *be, esp_err_t err, web_response_t *resp)
{
    if (err == ESP_ERR_NOT_SUPPORTED) {
        web_resp_error(resp, 415, "unsupported_format", "only MP3, mono, 16 kHz");
    } else if (err == ESP_ERR_INVALID_RESPONSE) {
        web_resp_error(resp, 415, "unsupported_format", "no decodable MP3 frame");
    } else if (!answer_storage_error(be, err, resp)) {
        ESP_LOGE(TAG, "upload not stored: %s", esp_err_to_name(err));
        web_resp_error(resp, 500, "storage_error", NULL);
    }
}

/* Streams the body into the open upload; on failure aborts it and fills resp. */
static bool stream_body(const web_backend_t *be, const web_request_t *req, storage_upload_t *up, size_t total,
                        char *buf, web_response_t *resp)
{
    size_t received = 0;
    while (received < total) {
        size_t want = total - received;
        if (want > WEB_UPLOAD_CHUNK) {
            want = WEB_UPLOAD_CHUNK;
        }
        int n = req->recv ? req->recv(req->recv_ctx, buf, want) : -1;
        if (n <= 0 || (size_t)n > want) {
            ESP_LOGW(TAG, "upload interrupted after %u of %u bytes", (unsigned)received, (unsigned)total);
            be->upload_abort(up);
            web_resp_error(resp, 400, "body_incomplete", NULL);
            resp->close_connection = true;
            return false;
        }
        esp_err_t err = be->upload_write(up, buf, (size_t)n);
        if (err != ESP_OK) {
            be->upload_abort(up);
            if (err == ESP_ERR_NO_MEM) {
                web_resp_error(resp, 507, "insufficient_storage", "the file does not fit");
            } else {
                ESP_LOGE(TAG, "upload write failed: %s", esp_err_to_name(err));
                web_resp_error(resp, 500, "storage_error", NULL);
            }
            return false;
        }
        received += (size_t)n;
    }
    return true;
}

void web_api_sound_put(const web_backend_t *be, const web_request_t *req, const char *id, const char *query,
                       web_response_t *resp)
{
    if (!is_audio_mpeg(req->content_type)) {
        web_resp_error(resp, 415, "unsupported_format", "Content-Type must be audio/mpeg");
        return;
    }
    if (req->content_length < 0) {
        web_resp_error(resp, 411, "length_required", NULL);
        return;
    }
    if (req->content_length == 0) {
        web_resp_error(resp, 400, "empty_body", NULL);
        return;
    }
    if ((uint64_t)req->content_length > SIZE_MAX) {
        web_resp_error(resp, 507, "insufficient_storage", "the file does not fit");
        return;
    }
    upload_meta_t meta;
    if (!parse_query(query, &meta, resp)) {
        return;
    }
    if (!be->sounds_available()) {
        web_resp_error(resp, 503, "storage_unavailable", NULL);
        return;
    }
    if (be->sound_in_use(id)) {
        web_resp_error(resp, 409, "busy", "the sound plays or waits in the queue");
        return;
    }
    storage_sound_t sound;
    bool existed = get_sound(be, id, &sound) == ESP_OK;
    char *buf = malloc(WEB_UPLOAD_CHUNK);
    if (!buf) {
        web_resp_error(resp, 500, "internal_error", "out of memory");
        return;
    }
    size_t total = (size_t)req->content_length;
    storage_upload_t *up = NULL;
    esp_err_t err = be->upload_begin(id, meta.has_title ? meta.title : NULL,
                                     meta.has_category ? meta.category : NULL, total, &up);
    if (err != ESP_OK) {
        free(buf);
        answer_begin_error(be, err, resp);
        return;
    }
    bool streamed = stream_body(be, req, up, total, buf, resp);
    free(buf);
    if (!streamed) {
        return;
    }
    if (be->sound_in_use(id)) { /* queued while the body arrived */
        be->upload_abort(up);
        web_resp_error(resp, 409, "busy", "the sound plays or waits in the queue");
        return;
    }
    err = be->upload_commit(up); /* frees up in all cases */
    if (err != ESP_OK) {
        answer_commit_error(be, err, resp);
        return;
    }
    if (get_sound(be, id, &sound) != ESP_OK) {
        web_resp_error(resp, 500, "storage_error", "stored but not listed");
        return;
    }
    ESP_LOGI(TAG, "sound %s %s, %u bytes", id, existed ? "replaced" : "added", (unsigned)total);
    web_json_t j;
    web_resp_writer(resp, &j);
    web_json_sound(&j, &sound);
    web_resp_json(resp, existed ? 200 : 201, &j);
}

/* ---- DELETE /sounds/{id} ---- */

void web_api_sound_delete(const web_backend_t *be, const char *id, web_response_t *resp)
{
    if (!be->sounds_available()) {
        web_resp_error(resp, 503, "storage_unavailable", NULL);
        return;
    }
    storage_sound_t sound;
    if (get_sound(be, id, &sound) != ESP_OK) {
        web_resp_error(resp, 404, "not_found", NULL);
        return;
    }
    if (be->sound_in_use(id)) {
        web_resp_error(resp, 409, "busy", "the sound plays or waits in the queue");
        return;
    }
    esp_err_t err = be->sound_delete(id);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "sound %s deleted", id);
        resp->status = 204;
        resp->body_len = 0;
    } else if (err == ESP_ERR_NOT_FOUND) {
        web_resp_error(resp, 404, "not_found", NULL);
    } else if (err == ESP_ERR_INVALID_STATE && !be->sounds_available()) {
        web_resp_error(resp, 503, "storage_unavailable", NULL);
    } else {
        ESP_LOGE(TAG, "delete %s failed: %s", id, esp_err_to_name(err));
        web_resp_error(resp, 500, "storage_error", NULL);
    }
}

/* ---- PATCH /sounds/{id}: new id, title or category without a new upload ---- */

static void update_sound(const web_backend_t *be, const char *id, const char *new_id, const char *title,
                         const char *category, web_response_t *resp)
{
    storage_sound_t sound;
    if (!be->sounds_available()) {
        web_resp_error(resp, 503, "storage_unavailable", NULL);
        return;
    }
    if (get_sound(be, id, &sound) != ESP_OK) {
        web_resp_error(resp, 404, "not_found", NULL);
        return;
    }
    const char *now = new_id ? new_id : id;
    const bool moved = strcmp(now, id) != 0;
    if (moved && get_sound(be, new_id, &sound) == ESP_OK) {
        web_resp_error(resp, 409, "id_taken", "another sound has this id");
        return;
    }
    /* A new id renames the data file and the queue names sounds by id; a title or category does neither. */
    if (moved && be->sound_in_use(id)) {
        web_resp_error(resp, 409, "busy", "the sound plays or waits in the queue");
        return;
    }
    const esp_err_t err = be->sound_update(id, new_id, title, category);
    if (err == ESP_OK && get_sound(be, now, &sound) == ESP_OK) {
        ESP_LOGI(TAG, "sound %s updated%s%s", id, moved ? ", now " : "", moved ? now : "");
        web_json_t j;
        web_resp_writer(resp, &j);
        web_json_sound(&j, &sound);
        web_resp_json(resp, 200, &j);
    } else if (err == ESP_OK) {
        web_resp_error(resp, 500, "storage_error", "stored but not listed");
    } else if (err == ESP_ERR_NOT_FOUND) {
        web_resp_error(resp, 404, "not_found", NULL);
    } else if (err == ESP_ERR_NOT_ALLOWED) {
        web_resp_error(resp, 409, "id_taken", "another sound has this id");
    } else if (err == ESP_ERR_INVALID_STATE) {
        if (!be->sounds_available()) {
            web_resp_error(resp, 503, "storage_unavailable", NULL);
        } else {
            web_resp_error(resp, 409, "busy", "the sound plays or an upload is running");
        }
    } else if (err == ESP_ERR_INVALID_ARG) {
        web_resp_error(resp, 400, "invalid_request", "id, title or category rejected");
    } else {
        ESP_LOGE(TAG, "update %s failed: %s", id, esp_err_to_name(err));
        web_resp_error(resp, 500, "storage_error", NULL);
    }
}

void web_api_sound_patch(const web_backend_t *be, const web_request_t *req, const char *id, web_response_t *resp)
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
    web_field_t f[] = {{"id", NULL}, {"title", NULL}, {"category", NULL}};
    const char *v[3] = {NULL, NULL, NULL};
    bool ok = web_collect_fields(root, f, 3, resp);
    for (size_t i = 0; ok && i < 3; i++) {
        if (f[i].item && !cJSON_IsString(f[i].item)) {
            web_resp_error_field(resp, "invalid_type", f[i].name);
            ok = false;
        } else if (f[i].item) {
            v[i] = f[i].item->valuestring;
        }
    }
    if (!ok) {
        /* resp holds the error */
    } else if (!v[0] && !v[1] && !v[2]) {
        web_resp_error(resp, 400, "invalid_request", "give id, title or category");
    } else if (v[0] && !web_name_valid(v[0], strlen(v[0]), STORAGE_ID_MAX)) {
        web_resp_error(resp, 400, "invalid_id", "^[a-z0-9_-]{1,48}$");
    } else if (v[1] && (!v[1][0] || strlen(v[1]) > STORAGE_TITLE_MAX || !text_valid(v[1]))) {
        web_resp_error(resp, 400, "invalid_title", "UTF-8 text of 1-64 bytes");
    } else if (v[2] && !web_name_valid(v[2], strlen(v[2]), STORAGE_CATEGORY_MAX)) {
        web_resp_error(resp, 400, "invalid_category", "^[a-z0-9_-]{1,32}$");
    } else {
        update_sound(be, id, v[0], v[1], v[2], resp);
    }
    cJSON_Delete(root);
}
