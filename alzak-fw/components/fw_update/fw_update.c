/*
 * Firmware update (plan M3). See fw_update.h. Built on esp_ota_ops: sequential writes erase the
 * slot sector by sector, esp_ota_end() verifies the image hash and, in signed builds
 * (CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT), its ECDSA signature against the public key
 * compiled into this firmware. No eFuse is touched.
 */
#include "fw_update.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "sdkconfig.h"

static const char *TAG = "fw_update";

#if defined(CONFIG_SECURE_SIGNED_ON_UPDATE_NO_SECURE_BOOT) || defined(CONFIG_SECURE_BOOT)
#define UPDATES_SIGNED 1
#else
#define UPDATES_SIGNED 0
#endif

#if UPDATES_SIGNED || defined(CONFIG_ALZAK_OTA_UNSIGNED_FOR_TESTS)
#define UPDATES_ACCEPTED 1
#else
#define UPDATES_ACCEPTED 0
#endif

_Static_assert(FW_UPDATE_HEADER_LEN ==
                   sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t),
               "header layout");

struct fw_update {
    esp_ota_handle_t handle;
    const esp_partition_t *part;
    size_t expected;
    size_t received;
    uint8_t head[FW_UPDATE_HEADER_LEN];
    size_t head_len;
    bool head_ok;
    char version[FW_UPDATE_VERSION_MAX + 1];
};

static bool s_busy;
static fw_header_check_t s_last_result = FW_HEADER_OK;

fw_header_check_t fw_update_check_header(const uint8_t *data, size_t len, const char *project, char *version,
                                         size_t version_len)
{
    if (data == NULL || len < FW_UPDATE_HEADER_LEN) {
        return FW_HEADER_SHORT;
    }
    esp_image_header_t h;
    memcpy(&h, data, sizeof(h));
    if (h.magic != ESP_IMAGE_HEADER_MAGIC || h.segment_count == 0) {
        return FW_HEADER_NOT_IMAGE;
    }
    if ((uint32_t)h.chip_id != (uint32_t)CONFIG_IDF_FIRMWARE_CHIP_ID) {
        return FW_HEADER_WRONG_CHIP;
    }
    esp_app_desc_t d;
    memcpy(&d, data + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t), sizeof(d));
    if (d.magic_word != ESP_APP_DESC_MAGIC_WORD) {
        return FW_HEADER_NOT_IMAGE;
    }
    if (project == NULL || strncmp(d.project_name, project, sizeof(d.project_name)) != 0) {
        return FW_HEADER_WRONG_PROJECT;
    }
    if (version != NULL && version_len > 0) {
        snprintf(version, version_len, "%.*s", (int)sizeof(d.version), d.version);
    }
    return FW_HEADER_OK;
}

const char *fw_update_header_reason(fw_header_check_t result)
{
    switch (result) {
    case FW_HEADER_OK:
        return "ok";
    case FW_HEADER_SHORT:
        return "too short for a firmware image";
    case FW_HEADER_NOT_IMAGE:
        return "not an ESP32 app image";
    case FW_HEADER_WRONG_CHIP:
        return "image for another chip";
    case FW_HEADER_WRONG_PROJECT:
    default:
        return "image of another project than Alzak";
    }
}

const char *fw_update_last_reason(void)
{
    return fw_update_header_reason(s_last_result);
}

esp_err_t fw_update_begin(size_t image_len, fw_update_t **out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *out = NULL;
    if (!UPDATES_ACCEPTED) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (s_busy) {
        return ESP_ERR_INVALID_STATE;
    }
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (part == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    if (image_len < FW_UPDATE_HEADER_LEN || image_len > part->size) {
        return ESP_ERR_INVALID_SIZE;
    }
    fw_update_t *u = calloc(1, sizeof(*u));
    if (u == NULL) {
        return ESP_ERR_NO_MEM;
    }
    /* Sequential writes: each sector is erased just before it is written, no long erase up front. */
    const esp_err_t err = esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &u->handle);
    if (err != ESP_OK) {
        free(u);
        return err;
    }
    u->part = part;
    u->expected = image_len;
    s_busy = true;
    s_last_result = FW_HEADER_OK;
    *out = u;
    ESP_LOGI(TAG, "update into %s started: %u bytes", part->label, (unsigned)image_len);
    return ESP_OK;
}

esp_err_t fw_update_write(fw_update_t *u, const void *data, size_t len)
{
    if (u == NULL || (data == NULL && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (len > u->expected - u->received) {
        return ESP_ERR_INVALID_SIZE;
    }
    const uint8_t *p = data;
    size_t rest = len;
    if (!u->head_ok) {
        /* Keep the header until it is complete, then check it before anything reaches the flash. */
        size_t take = FW_UPDATE_HEADER_LEN - u->head_len;
        take = take < rest ? take : rest;
        memcpy(&u->head[u->head_len], p, take);
        u->head_len += take;
        p += take;
        rest -= take;
        u->received += take;
        if (u->head_len < FW_UPDATE_HEADER_LEN) {
            return ESP_OK;
        }
        const esp_app_desc_t *self = esp_app_get_description();
        s_last_result = fw_update_check_header(u->head, u->head_len, self->project_name, u->version,
                                               sizeof(u->version));
        if (s_last_result != FW_HEADER_OK) {
            ESP_LOGW(TAG, "update rejected: %s", fw_update_header_reason(s_last_result));
            return ESP_ERR_NOT_SUPPORTED;
        }
        u->head_ok = true;
        const esp_err_t err = esp_ota_write(u->handle, u->head, u->head_len);
        if (err != ESP_OK) {
            return err;
        }
    }
    if (rest > 0) {
        const esp_err_t err = esp_ota_write(u->handle, p, rest);
        if (err != ESP_OK) {
            return err;
        }
        u->received += rest;
    }
    return ESP_OK;
}

esp_err_t fw_update_finish(fw_update_t *u, char *version, size_t version_len)
{
    if (u == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!u->head_ok || u->received != u->expected) {
        fw_update_abort(u);
        return ESP_ERR_INVALID_SIZE;
    }
    /* Verifies the image hash and, in signed builds, the signature; frees the handle either way. */
    esp_err_t err = esp_ota_end(u->handle);
    if (err == ESP_OK) {
        err = esp_ota_set_boot_partition(u->part);
    }
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "update %s written to %s: restart to run it", u->version, u->part->label);
        if (version != NULL && version_len > 0) {
            snprintf(version, version_len, "%s", u->version);
        }
    } else {
        ESP_LOGW(TAG, "update rejected: %s", esp_err_to_name(err));
    }
    s_busy = false;
    free(u);
    return err == ESP_ERR_OTA_VALIDATE_FAILED ? ESP_ERR_INVALID_CRC : err;
}

void fw_update_abort(fw_update_t *u)
{
    if (u == NULL) {
        return;
    }
    esp_ota_abort(u->handle);
    s_busy = false;
    free(u);
    ESP_LOGI(TAG, "update aborted: the running firmware stays");
}

void fw_update_info(fw_update_info_t *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->updates_accepted = UPDATES_ACCEPTED;
    snprintf(out->version, sizeof(out->version), "%s", esp_app_get_description()->version);
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (run != NULL) {
        snprintf(out->running, sizeof(out->running), "%s", run->label);
        esp_ota_img_states_t state;
        out->pending_verify =
            esp_ota_get_state_partition(run, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
    }
    const esp_partition_t *bad = esp_ota_get_last_invalid_partition();
    if (bad != NULL) {
        snprintf(out->rolled_back, sizeof(out->rolled_back), "%s", bad->label);
    }
}

void fw_update_confirm(bool healthy)
{
#if CONFIG_ALZAK_OTA_TEST_FAIL_SELFTEST
    ESP_LOGW(TAG, "test image: the self-test fails on purpose");
    healthy = false;
#endif
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (run == NULL || esp_ota_get_state_partition(run, &state) != ESP_OK || state != ESP_OTA_IMG_PENDING_VERIFY) {
        return; /* flashed over USB, or already confirmed */
    }
    if (healthy) {
        const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
        ESP_LOGI(TAG, "update confirmed: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGE(TAG, "update failed its self-test: returning to the previous firmware");
    esp_ota_mark_app_invalid_rollback_and_reboot();
}
