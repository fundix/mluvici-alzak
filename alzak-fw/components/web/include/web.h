#pragma once

/*
 * HTTP server of the Alzak firmware: the Czech web UI at / (web_ui.h), REST API v1 under /api/v1
 * (plan §6) and the setup page of the network component. Plain HTTP for the LAN; TLS belongs to an
 * internal reverse proxy.
 * Handlers never wait for playback: they hand requests to the player and answer at once.
 */

#include "esp_err.h"
#include "esp_http_server.h"
#include "storage.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * How the Bluetooth button mapping is read and saved. main/ble_actions.c owns the defaults and the
 * copy the button uses, so the web changes the mapping through it.
 */
typedef struct {
    void (*get)(storage_btn_binding_t out[STORAGE_BTN_EVENTS]);
    esp_err_t (*set)(const storage_btn_binding_t map[STORAGE_BTN_EVENTS]);
    void (*sound_renamed)(const char *old_id, const char *new_id); /* PATCH /sounds/{id} gave a new id */
} web_button_hooks_t;

/** Call before web_start(). Without hooks GET /button reports the button as unavailable. */
void web_set_button_hooks(const web_button_hooks_t *hooks);

/** Starts the server on port 80 and registers all handlers. Needs storage, player and network started. */
esp_err_t web_start(void);

/** The running server, or NULL. */
httpd_handle_t web_server(void);

#ifdef __cplusplus
}
#endif
