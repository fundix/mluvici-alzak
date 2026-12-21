/*
 * Serves the embedded web UI (web_ui.h). The files stay compressed in flash and go out as they
 * are; a matching If-None-Match gets 304 without a body.
 */
#include <string.h>
#include "esp_log.h"
#include "web_ui.h"

#define WEB_UI_INM_MAX 128 /* If-None-Match values longer than this are ignored (full answer) */

static const char *TAG = "web_ui";

bool web_ui_etag_matches(const web_ui_asset_t *asset, const char *if_none_match)
{
    if (!asset || !if_none_match) {
        return false;
    }
    const char *p = if_none_match + strspn(if_none_match, " \t");
    size_t n = strcspn(p, " \t");
    if (n == 1 && p[0] == '*' && p[1 + strspn(p + 1, " \t")] == '\0') {
        return true;
    }
    /* An ETag carries its quotes and never contains one, so a substring hit is an exact list entry
     * ("a", W/"a" or a list like "x", "a"). */
    return strstr(if_none_match, asset->etag) != NULL;
}

static void set_common_headers(httpd_req_t *req, const web_ui_asset_t *a)
{
    httpd_resp_set_type(req, a->content_type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    httpd_resp_set_hdr(req, "ETag", a->etag);
    httpd_resp_set_hdr(req, "Content-Security-Policy", WEB_UI_CSP);
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
}

static bool not_modified(httpd_req_t *req, const web_ui_asset_t *a)
{
    char inm[WEB_UI_INM_MAX];
    size_t len = httpd_req_get_hdr_value_len(req, "If-None-Match");
    return len > 0 && len < sizeof(inm) &&
           httpd_req_get_hdr_value_str(req, "If-None-Match", inm, sizeof(inm)) == ESP_OK &&
           web_ui_etag_matches(a, inm);
}

static esp_err_t asset_handler(httpd_req_t *req)
{
    const web_ui_asset_t *a = req->user_ctx;
    set_common_headers(req, a); /* at most 6 extra headers: httpd allows 8 by default */
    if (not_modified(req, a)) {
        httpd_resp_set_status(req, "304 Not Modified");
        return httpd_resp_send(req, NULL, 0);
    }
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    return httpd_resp_send(req, (const char *)a->gz, (ssize_t)a->gz_len);
}

esp_err_t web_ui_register(httpd_handle_t server)
{
    for (size_t i = 0; i < web_ui_asset_count; i++) {
        const httpd_uri_t uri = {
            .uri = web_ui_assets[i].path,
            .method = HTTP_GET,
            .handler = asset_handler,
            .user_ctx = (void *)&web_ui_assets[i],
        };
        esp_err_t err = httpd_register_uri_handler(server, &uri);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "%s not registered: %s", web_ui_assets[i].path, esp_err_to_name(err));
            return err;
        }
    }
    return ESP_OK;
}
