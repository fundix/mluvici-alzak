/*
 * GET /button and PATCH /button/bindings (plan M2a): state of the Bluetooth button and what each
 * kind of press does. Admin only (the router checks the token). The button's address and key
 * never leave the device. A binding names a sound by its stable ID; a sound deleted later stays
 * bound and is reported as missing (the press then plays nothing).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "web_api_priv.h"

static const char *const EVENTS[STORAGE_BTN_EVENTS] = {"press", "double", "triple", "long"};

static bool category_exists(const web_backend_t *be, const char *category)
{
    if (!be->sounds_available()) {
        return false;
    }
    char (*cats)[STORAGE_CATEGORY_MAX + 1] = malloc(STORAGE_MAX_SOUNDS * sizeof(*cats));
    if (cats == NULL) {
        return false;
    }
    size_t n = be->categories(cats, STORAGE_MAX_SOUNDS);
    n = n > STORAGE_MAX_SOUNDS ? STORAGE_MAX_SOUNDS : n;
    bool found = false;
    for (size_t i = 0; i < n && !found; i++) {
        cats[i][STORAGE_CATEGORY_MAX] = '\0';
        found = strcmp(cats[i], category) == 0;
    }
    free(cats);
    return found;
}

static void write_binding(web_json_t *j, const web_backend_t *be, const storage_btn_binding_t *b)
{
    wj_obj_begin(j);
    if (b->action == STORAGE_BTN_ACTION_PLAY) {
        storage_sound_t s;
        const bool found = be->sounds_available() && be->sound_get(b->arg, &s) == ESP_OK;
        if (found) {
            s.title[STORAGE_TITLE_MAX] = '\0';
        }
        wj_kstr(j, "action", "play");
        wj_kstr(j, "id", b->arg);
        wj_kstr(j, "title", found ? s.title : NULL);
        wj_kbool(j, "missing", !found);
    } else if (b->action == STORAGE_BTN_ACTION_RANDOM) {
        const bool whole_library = b->arg[0] == '\0';
        wj_kstr(j, "action", "random");
        wj_kstr(j, "category", whole_library ? NULL : b->arg);
        wj_kbool(j, "missing", !whole_library && !category_exists(be, b->arg));
    } else {
        wj_kstr(j, "action", "none");
    }
    wj_obj_end(j);
}

static void answer_button(const web_backend_t *be, web_response_t *resp)
{
    const bool available = be->button_available();
    bt_button_info_t bi = {0};
    if (available) {
        be->button_info(&bi);
    }
    storage_settings_t st;
    const bool enabled = be->settings_load(&st) == ESP_OK && st.bt_keyboard_enabled;
    storage_btn_binding_t map[STORAGE_BTN_EVENTS];
    be->button_map_get(map);

    web_json_t j;
    web_resp_writer(resp, &j);
    wj_reserve(&j, 640);
    wj_obj_begin(&j);
    wj_kbool(&j, "available", available); /* built with Bluetooth */
    wj_kbool(&j, "enabled", enabled);     /* Bluetooth controls switched on (applies after a restart) */
    wj_kbool(&j, "listening", bi.listening);
    wj_kbool(&j, "learning", bi.learning);
    wj_kbool(&j, "bound", bi.bound);
    wj_kbool(&j, "key", bi.bound && bi.has_key);
    wj_key(&j, "last_seen_s");
    if (bi.seen) {
        wj_uint(&j, bi.last_seen_s);
    } else {
        wj_null(&j);
    }
    wj_key(&j, "rssi");
    if (bi.seen) {
        wj_int(&j, bi.rssi);
    } else {
        wj_null(&j);
    }
    wj_key(&j, "battery");
    if (bi.seen && bi.has_battery) {
        wj_uint(&j, bi.battery_pct);
    } else {
        wj_null(&j);
    }
    wj_kuint(&j, "presses", bi.presses);
    wj_kuint(&j, "rejected", bi.rejected);
    wj_key(&j, "bindings");
    wj_obj_begin(&j);
    for (size_t i = 0; i < STORAGE_BTN_EVENTS; i++) {
        map[i].arg[sizeof(map[i].arg) - 1] = '\0';
        wj_key(&j, EVENTS[i]);
        write_binding(&j, be, &map[i]);
    }
    wj_obj_end(&j);
    wj_obj_end(&j);
    web_resp_json(resp, 200, &j);
}

void web_api_button_get(const web_backend_t *be, web_response_t *resp)
{
    answer_button(be, resp);
}

/* "<event>: <text>" as the error detail */
static void binding_error(web_response_t *resp, int status, const char *code, const char *event, const char *text)
{
    char detail[64];
    snprintf(detail, sizeof(detail), "%s: %s", event, text);
    web_resp_error(resp, status, code, detail);
}

/** One binding of the body: false with resp filled when it is invalid or names an unknown sound. */
static bool parse_binding(const web_backend_t *be, const char *event, const cJSON *obj, storage_btn_binding_t *out,
                          web_response_t *resp)
{
    if (!cJSON_IsObject(obj)) {
        web_resp_error_field(resp, "invalid_type", event);
        return false;
    }
    web_field_t f[] = {{"action", NULL}, {"id", NULL}, {"category", NULL}};
    if (!web_collect_fields(obj, f, 3, resp)) {
        return false;
    }
    const cJSON *action = f[0].item, *id = f[1].item, *category = f[2].item;
    if (action == NULL) {
        binding_error(resp, 400, "invalid_request", event, "action is required");
        return false;
    }
    for (size_t i = 0; i < 3; i++) {
        /* a null category means the whole library */
        if (f[i].item && !cJSON_IsString(f[i].item) && !(i == 2 && cJSON_IsNull(f[i].item))) {
            web_resp_error_field(resp, "invalid_type", f[i].name);
            return false;
        }
    }
    const char *a = action->valuestring;
    const char *cat = cJSON_IsString(category) ? category->valuestring : NULL;
    storage_btn_binding_t b = {0};
    if (strcmp(a, "none") == 0) {
        if (id || category) {
            binding_error(resp, 400, "invalid_request", event, "none takes no id or category");
            return false;
        }
        b.action = STORAGE_BTN_ACTION_NONE;
    } else if (strcmp(a, "play") == 0) {
        if (!id || category) {
            binding_error(resp, 400, "invalid_request", event, "play needs an id and no category");
            return false;
        }
        if (!web_name_valid(id->valuestring, strlen(id->valuestring), STORAGE_ID_MAX)) {
            web_resp_error(resp, 400, "invalid_id", "^[a-z0-9_-]{1,48}$");
            return false;
        }
        if (!be->sounds_available()) {
            web_resp_error(resp, 503, "storage_unavailable", NULL);
            return false;
        }
        storage_sound_t s;
        if (be->sound_get(id->valuestring, &s) != ESP_OK) {
            binding_error(resp, 404, "not_found", event, "no such sound");
            return false;
        }
        b.action = STORAGE_BTN_ACTION_PLAY;
        snprintf(b.arg, sizeof(b.arg), "%s", id->valuestring);
    } else if (strcmp(a, "random") == 0) {
        if (id) {
            binding_error(resp, 400, "invalid_request", event, "random takes a category, not an id");
            return false;
        }
        if (cat) {
            if (!web_name_valid(cat, strlen(cat), STORAGE_CATEGORY_MAX)) {
                web_resp_error(resp, 400, "invalid_category", "^[a-z0-9_-]{1,32}$");
                return false;
            }
            if (!be->sounds_available()) {
                web_resp_error(resp, 503, "storage_unavailable", NULL);
                return false;
            }
            if (!category_exists(be, cat)) {
                binding_error(resp, 404, "not_found", event, "no such category");
                return false;
            }
            snprintf(b.arg, sizeof(b.arg), "%s", cat);
        }
        b.action = STORAGE_BTN_ACTION_RANDOM;
    } else {
        binding_error(resp, 400, "invalid_request", event, "action is none, play or random");
        return false;
    }
    *out = b;
    return true;
}

void web_api_button_patch(const web_backend_t *be, const web_request_t *req, web_response_t *resp)
{
    char body[WEB_JSON_BODY_MAX + 1];
    size_t len;
    if (!web_read_json_body(req, body, &len, resp)) {
        return;
    }
    if (!be->button_available()) {
        web_resp_error(resp, 501, "not_implemented", "firmware built without Bluetooth");
        return;
    }
    cJSON *root = web_parse_object(body, len, resp);
    if (!root) {
        return;
    }
    web_field_t f[STORAGE_BTN_EVENTS];
    for (size_t i = 0; i < STORAGE_BTN_EVENTS; i++) {
        f[i] = (web_field_t){EVENTS[i], NULL};
    }
    storage_btn_binding_t map[STORAGE_BTN_EVENTS];
    bool any = false;
    if (!web_collect_fields(root, f, STORAGE_BTN_EVENTS, resp)) {
        goto out;
    }
    /* All given bindings are checked before anything is saved: one bad entry changes nothing. */
    be->button_map_get(map);
    for (size_t i = 0; i < STORAGE_BTN_EVENTS; i++) {
        if (f[i].item) {
            any = true;
            if (!parse_binding(be, EVENTS[i], f[i].item, &map[i], resp)) {
                goto out;
            }
        }
    }
    if (!any) {
        web_resp_error(resp, 400, "invalid_request", "no bindings given");
        goto out;
    }
    if (be->button_map_set(map) != ESP_OK) {
        web_resp_error(resp, 500, "storage_error", "bindings not saved");
        goto out;
    }
    answer_button(be, resp);
out:
    cJSON_Delete(root);
}
