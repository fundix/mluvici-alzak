/*
 * POST /ota (plan §6, M3): streams a signed app image into the inactive OTA slot. The player is
 * in maintenance meanwhile (plays answer 503) and the HTTP server, with its single task, serves
 * nothing else. On success the device restarts into the new image; on any error the running
 * firmware stays the boot image and the connection is closed, so the rest of a large body is not
 * read.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "esp_log.h"
#include "web_api_priv.h"

static const char *TAG = "web_ota";

#define OCTET_STREAM "application/octet-stream"

static bool is_octet_stream(const char *ct)
{
    const size_t n = strlen(OCTET_STREAM);
    return ct != NULL && strncasecmp(ct, OCTET_STREAM, n) == 0 && (ct[n] == '\0' || ct[n] == ';' || ct[n] == ' ');
}

/* An error before or while the body arrives: the client may still send megabytes. */
static void fail(web_response_t *resp, int status, const char *code, const char *detail)
{
    web_resp_error(resp, status, code, detail);
    resp->close_connection = true;
}

static void answer_begin_error(esp_err_t err, web_response_t *resp)
{
    switch (err) {
    case ESP_ERR_INVALID_SIZE:
        fail(resp, 413, "body_too_large", "not the size of a firmware image for the update slot");
        break;
    case ESP_ERR_INVALID_STATE:
        fail(resp, 409, "busy", "another update runs");
        break;
    case ESP_ERR_NOT_SUPPORTED:
        fail(resp, 501, "not_implemented", "this firmware is built without signed updates, see README");
        break;
    default:
        ESP_LOGE(TAG, "update not started: %s", esp_err_to_name(err));
        fail(resp, 500, "internal_error", NULL);
        break;
    }
}

static void answer_write_error(const web_backend_t *be, esp_err_t err, web_response_t *resp)
{
    if (err == ESP_ERR_NOT_SUPPORTED) {
        fail(resp, 415, "unsupported_format", be->ota_reject_reason());
    } else if (err == ESP_ERR_INVALID_SIZE) {
        fail(resp, 400, "invalid_image", "longer than announced");
    } else {
        ESP_LOGE(TAG, "update write failed: %s", esp_err_to_name(err));
        fail(resp, 500, "storage_error", "flash write failed");
    }
}

/* Streams the body into the update; on failure aborts it and fills resp. */
static bool stream_image(const web_backend_t *be, const web_request_t *req, fw_update_t *u, size_t total,
                         char *buf, web_response_t *resp)
{
    size_t received = 0;
    while (received < total) {
        size_t want = total - received;
        want = want > WEB_UPLOAD_CHUNK ? WEB_UPLOAD_CHUNK : want;
        const int n = req->recv ? req->recv(req->recv_ctx, buf, want) : -1;
        if (n <= 0 || (size_t)n > want) {
            ESP_LOGW(TAG, "update interrupted after %u of %u bytes", (unsigned)received, (unsigned)total);
            be->ota_abort(u);
            fail(resp, 400, "body_incomplete", NULL);
            return false;
        }
        const esp_err_t err = be->ota_write(u, buf, (size_t)n);
        if (err != ESP_OK) {
            be->ota_abort(u);
            answer_write_error(be, err, resp);
            return false;
        }
        received += (size_t)n;
    }
    return true;
}

void web_api_ota(const web_backend_t *be, const web_request_t *req, web_response_t *resp)
{
    fw_update_info_t info;
    be->firmware_info(&info);
    if (!info.updates_accepted) {
        answer_begin_error(ESP_ERR_NOT_SUPPORTED, resp);
        return;
    }
    if (!is_octet_stream(req->content_type)) {
        fail(resp, 415, "unsupported_format", "Content-Type must be " OCTET_STREAM);
        return;
    }
    if (req->content_length < 0) {
        fail(resp, 411, "length_required", NULL);
        return;
    }
    if (req->content_length == 0) {
        web_resp_error(resp, 400, "empty_body", NULL);
        return;
    }
    if ((uint64_t)req->content_length > SIZE_MAX) {
        answer_begin_error(ESP_ERR_INVALID_SIZE, resp);
        return;
    }
    char *buf = malloc(WEB_UPLOAD_CHUNK);
    if (buf == NULL) {
        fail(resp, 500, "internal_error", "out of memory");
        return;
    }
    const size_t total = (size_t)req->content_length;
    be->set_maintenance(true); /* stop playback before the flash is written */
    fw_update_t *u = NULL;
    esp_err_t err = be->ota_begin(total, &u);
    if (err != ESP_OK) {
        free(buf);
        be->set_maintenance(false);
        answer_begin_error(err, resp);
        return;
    }
    const bool streamed = stream_image(be, req, u, total, buf, resp);
    free(buf);
    if (!streamed) {
        be->set_maintenance(false);
        return;
    }
    char version[FW_UPDATE_VERSION_MAX + 1] = "";
    err = be->ota_finish(u, version, sizeof(version)); /* frees u */
    if (err != ESP_OK) {
        be->set_maintenance(false);
        if (err == ESP_ERR_INVALID_CRC) {
            web_resp_error(resp, 400, "invalid_image", "signature or checksum check failed");
        } else if (err == ESP_ERR_INVALID_SIZE) {
            web_resp_error(resp, 400, "invalid_image", "incomplete image");
        } else {
            ESP_LOGE(TAG, "update not finished: %s", esp_err_to_name(err));
            web_resp_error(resp, 500, "storage_error", NULL);
        }
        return;
    }
    ESP_LOGI(TAG, "firmware %s accepted: restarting", version);
    web_json_t j;
    web_resp_writer(resp, &j);
    wj_obj_begin(&j);
    wj_kstr(&j, "state", "restarting");
    wj_kstr(&j, "version", version);
    wj_obj_end(&j);
    web_resp_json(resp, 200, &j);
    be->restart_soon(); /* maintenance stays on until the restart */
}
