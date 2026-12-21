#pragma once

/*
 * The Czech web UI (plan M2): the files of components/web/www, gzip-compressed at build time by
 * tools/embed_assets.py into a generated table and served from flash as they are, with
 * Content-Encoding: gzip, an ETag from the compressed bytes and Cache-Control: no-cache, so a
 * browser revalidates with one cheap request and gets 304 while the firmware is unchanged.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "esp_http_server.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Sent with every UI file. The page has no inline scripts, styles or event handlers. */
#define WEB_UI_CSP                                                                                  \
    "default-src 'self'; script-src 'self'; style-src 'self'; img-src 'self' data:; "               \
    "media-src 'self' blob:; connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; "         \
    "form-action 'self'"

typedef struct {
    const char *path;          /* URI path: "/" for index.html, "/<name>" otherwise */
    const char *content_type;  /* with charset=utf-8 */
    const uint8_t *gz;         /* one gzip member: no file name, mtime 0 */
    size_t gz_len;
    size_t raw_len;            /* size before compression */
    const char *etag;          /* strong validator with its quotes, e.g. "\"0123456789abcdef\"" */
} web_ui_asset_t;

/* Generated table (web_ui_assets.c in the build directory). */
extern const web_ui_asset_t web_ui_assets[];
extern const size_t web_ui_asset_count;

/** True if an If-None-Match value names the asset's ETag (weak or strong) or is "*". */
bool web_ui_etag_matches(const web_ui_asset_t *asset, const char *if_none_match);

/** Registers one GET handler per asset: uses web_ui_asset_count URI handler slots. */
esp_err_t web_ui_register(httpd_handle_t server);

#ifdef __cplusplus
}
#endif
