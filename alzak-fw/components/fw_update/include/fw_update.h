#pragma once
/*
 * Firmware update over the network (plan M3): writes a signed app image into the inactive OTA
 * slot in blocks, checks that it is an Alzak image for this chip, lets ESP-IDF verify its
 * signature and hash, and switches the boot slot. After the restart the new image confirms itself
 * once storage, audio and the player started; otherwise the bootloader returns to the old one.
 *
 * Updates are accepted only by firmware built with signature checking (sdkconfig.ota_signed).
 * Not thread-safe: one update at a time, from one task (the HTTP server task).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Image header (24) + first segment header (8) + app description (256): enough to check an image. */
#define FW_UPDATE_HEADER_LEN 288
#define FW_UPDATE_VERSION_MAX 32
#define FW_UPDATE_LABEL_MAX 16

typedef struct fw_update fw_update_t;

typedef enum {
    FW_HEADER_OK,
    FW_HEADER_SHORT,         /* fewer than FW_UPDATE_HEADER_LEN bytes */
    FW_HEADER_NOT_IMAGE,     /* not an ESP app image, or no app description */
    FW_HEADER_WRONG_CHIP,    /* built for another chip */
    FW_HEADER_WRONG_PROJECT, /* another project than the running firmware */
} fw_header_check_t;

typedef struct {
    bool updates_accepted; /* built with signature checking (or the unit test switch) */
    char version[FW_UPDATE_VERSION_MAX + 1];
    char running[FW_UPDATE_LABEL_MAX + 1];      /* running slot, e.g. "ota_0" */
    bool pending_verify;                        /* updated, not yet confirmed */
    char rolled_back[FW_UPDATE_LABEL_MAX + 1];  /* slot of an update that failed, "" if none */
} fw_update_info_t;

/**
 * Checks the first FW_UPDATE_HEADER_LEN bytes of an image: ESP image magic, chip of this build,
 * app description and project name. Copies the image version (may be NULL).
 */
fw_header_check_t fw_update_check_header(const uint8_t *data, size_t len, const char *project, char *version,
                                         size_t version_len);

/** English reason for a failed header check, for logs and API answers. */
const char *fw_update_header_reason(fw_header_check_t result);

/**
 * Starts writing an image of image_len bytes into the inactive slot.
 * ESP_ERR_NOT_SUPPORTED: this firmware is built without signature checking.
 * ESP_ERR_INVALID_SIZE: smaller than a header or larger than the slot.
 * ESP_ERR_INVALID_STATE: another update runs.
 */
esp_err_t fw_update_begin(size_t image_len, fw_update_t **out);

/**
 * Writes the next part of the image. ESP_ERR_NOT_SUPPORTED when the header is not an Alzak image
 * for this chip (see fw_update_last_reason()); ESP_ERR_INVALID_SIZE past the announced length.
 * On an error call fw_update_abort().
 */
esp_err_t fw_update_write(fw_update_t *update, const void *data, size_t len);

/**
 * Verifies the complete image (hash; signature in signed builds) and makes it the boot image.
 * ESP_ERR_INVALID_CRC: verification failed (wrong signature, damaged image). Frees update in all
 * cases. version receives the new image's version (may be NULL).
 */
esp_err_t fw_update_finish(fw_update_t *update, char *version, size_t version_len);

/** Discards the partly written image; the running one stays the boot image. Frees update. */
void fw_update_abort(fw_update_t *update);

/** Reason of the last header rejection by fw_update_write(). */
const char *fw_update_last_reason(void);

void fw_update_info(fw_update_info_t *out);

/**
 * Call once after start-up. An image that was just updated is confirmed when healthy (storage,
 * audio and player started; Wi-Fi does not count), otherwise marked invalid and the device restarts
 * into the previous image. Does nothing for an image flashed over USB.
 */
void fw_update_confirm(bool healthy);

#ifdef __cplusplus
}
#endif
