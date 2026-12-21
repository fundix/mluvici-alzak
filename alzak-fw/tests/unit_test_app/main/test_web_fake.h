#pragma once

/* Fake firmware behind the REST API core, shared by test_web.c and test_web_sounds.c. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "cJSON.h"
#include "web_api.h"

#define TW_PLAYER_TOKEN "0123456789abcdef0123456789abcdef"
#define TW_ADMIN_TOKEN  "fedcba9876543210fedcba9876543210"
#define TW_AUTH_PLAYER  "Bearer " TW_PLAYER_TOKEN
#define TW_AUTH_ADMIN   "Bearer " TW_ADMIN_TOKEN
#define TW_MAX_SOUNDS   8

typedef struct {
    /* player */
    player_result_t next_play;  /* returned by play_id and play_category */
    int play_calls;
    bool played_category;
    char played[PLAYER_ID_MAX + 1];
    player_priority_t priority;
    int stop_calls;
    bool muted;
    int set_muted_calls;
    bool in_use;
    int busy_from_check;        /* sound_in_use() is true from this check on; 0: never */
    int in_use_checks;
    bool playing;
    /* audio engine */
    uint8_t volume;
    int set_volume_calls;
    /* storage */
    bool available;
    bool unavailable_on_begin;  /* upload_begin() makes the sounds unavailable */
    storage_settings_t stored;
    esp_err_t load_err;
    esp_err_t save_err;
    int save_calls;
    storage_sound_t sounds[TW_MAX_SOUNDS];
    size_t n_sounds;
    int library_calls;          /* calls that read or change the sound library */
    esp_err_t begin_err, write_err, commit_err, delete_err;
    int write_fail_at;          /* number of the write call that returns write_err; 0: none */
    int begin_calls, write_calls, commit_calls, abort_calls, delete_calls;
    char begin_id[STORAGE_ID_MAX + 1];
    char begin_title[STORAGE_TITLE_MAX + 1];
    char begin_category[STORAGE_CATEGORY_MAX + 1];
    bool begin_title_null, begin_category_null;
    size_t begin_expected;
    size_t written;
    size_t max_write;
    bool data_ok;               /* every written byte matched the generated body */
    /* network */
    network_status_t net;
    /* firmware update */
    fw_update_info_t fw;        /* returned by firmware_info */
    esp_err_t ota_begin_err, ota_write_err, ota_finish_err;
    int ota_write_fail_at;      /* number of the write call that returns ota_write_err; 0: none */
    int ota_begin_calls, ota_write_calls, ota_finish_calls, ota_abort_calls, restart_calls;
    size_t ota_expected, ota_written;
    int maintenance_on, maintenance_off;
    bool maintenance;
    /* Bluetooth button (test_web_button.c) */
    bool button_available;
    bt_button_info_t button;                               /* returned by button_info */
    storage_btn_binding_t button_map[STORAGE_BTN_EVENTS]; /* the saved mapping */
    esp_err_t button_set_err;
    int button_set_calls;
    /* PATCH /sounds/{id} (test_web_rename.c): arguments of the last sound_update, "" for NULL */
    esp_err_t update_err;
    int update_calls;
    char update_new_id[STORAGE_ID_MAX + 1];
    char update_title[STORAGE_TITLE_MAX + 1];
    char update_category[STORAGE_CATEGORY_MAX + 1];
} tw_fake_t;

extern tw_fake_t tw;
extern const web_backend_t tw_backend;
extern web_response_t tw_resp; /* answer of the last request */
extern cJSON *tw_json;         /* its parsed body, NULL when there is none */

/** Default state: storage available, sounds "lokalne" (dev) and "tiket" (office), player idle. */
void tw_reset(void);

/* Fake Bluetooth button (test_web_button.c), part of tw_backend; tw_reset() calls tw_button_reset(). */
void tw_button_reset(void);
bool tw_fake_button_available(void);
void tw_fake_button_info(bt_button_info_t *out);
void tw_fake_button_map_get(storage_btn_binding_t out[STORAGE_BTN_EVENTS]);
esp_err_t tw_fake_button_map_set(const storage_btn_binding_t map[STORAGE_BTN_EVENTS]);

/* Fake sound_update (test_web_rename.c), part of tw_backend: changes tw.sounds like the storage. */
esp_err_t tw_fake_sound_update(const char *id, const char *new_id, const char *title, const char *category);

/** One request with an optional JSON body. Returns the HTTP status. */
int tw_call(web_method_t method, const char *uri, const char *auth, const char *body);

/**
 * PUT with a generated binary body: available bytes can be read (then the client "closes"),
 * content_length is the announced length (-1: none), each read returns at most chunk bytes
 * (0: no limit), and reads fail once fail_after bytes were delivered (-1: never).
 */
int tw_upload(const char *uri, const char *auth, const char *content_type, size_t available,
              int64_t content_length, size_t chunk, long fail_after);

/** Like tw_upload() with any method (POST /ota). */
int tw_send(web_method_t method, const char *uri, const char *auth, const char *content_type, size_t available,
            int64_t content_length, size_t chunk, long fail_after);

/** Runs a hand-made request against the fake; the answer lands in tw_resp and tw_json. */
int tw_run(const web_request_t *req);

/** How often the last request read its body. */
int tw_recv_calls(void);

/** "error" of the last answer, "" if none. */
const char *tw_error(void);

/** Checks the HTTP status and the error code of one request. */
#define EXPECT(status, code, call)                       \
    do {                                                 \
        TEST_ASSERT_EQUAL_MESSAGE(status, call, #call);  \
        TEST_ASSERT_EQUAL_STRING(code, tw_error());      \
    } while (0)
