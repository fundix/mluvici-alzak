/*
 * fw_update on the real OTA slots of the unit test app (QEMU or board): header checks on the
 * running image, an update with a copy of the running image, a damaged copy, and the limits.
 * The test app sets CONFIG_ALZAK_OTA_UNSIGNED_FOR_TESTS; the firmware accepts signed images only,
 * and ESP-IDF checks the signature inside esp_ota_end() (tested on the board, see README).
 * Every test leaves the running image as the boot image.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "fw_update.h"
#include "unity.h"

#define COPY_CHUNK 4096
#define DESC_OFFSET (sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t))

static uint8_t s_zero[COPY_CHUNK];

static const esp_partition_t *running(void)
{
    const esp_partition_t *p = esp_ota_get_running_partition();
    TEST_ASSERT_NOT_NULL(p);
    return p;
}

static size_t running_image_len(void)
{
    const esp_partition_pos_t pos = {.offset = running()->address, .size = running()->size};
    esp_image_metadata_t meta;
    TEST_ASSERT_EQUAL(ESP_OK, esp_image_get_metadata(&pos, &meta));
    return meta.image_len;
}

static void read_header(uint8_t h[FW_UPDATE_HEADER_LEN])
{
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_read(running(), 0, h, FW_UPDATE_HEADER_LEN));
}

/* Streams the running image into the update; flips one bit at flip_at (SIZE_MAX: none). */
static esp_err_t copy_running(fw_update_t *u, size_t len, size_t flip_at)
{
    uint8_t *buf = malloc(COPY_CHUNK);
    TEST_ASSERT_NOT_NULL(buf);
    esp_err_t err = ESP_OK;
    for (size_t off = 0; off < len && err == ESP_OK; off += COPY_CHUNK) {
        const size_t n = len - off < COPY_CHUNK ? len - off : COPY_CHUNK;
        TEST_ASSERT_EQUAL(ESP_OK, esp_partition_read(running(), off, buf, n));
        if (flip_at >= off && flip_at < off + n) {
            buf[flip_at - off] ^= 0x01;
        }
        err = fw_update_write(u, buf, n);
    }
    free(buf);
    return err;
}

TEST_CASE("fw_update: header checks on the running image", "[fw_update]")
{
    uint8_t h[FW_UPDATE_HEADER_LEN], bad[FW_UPDATE_HEADER_LEN];
    read_header(h);
    const esp_app_desc_t *self = esp_app_get_description();
    char version[FW_UPDATE_VERSION_MAX + 1] = "";
    TEST_ASSERT_EQUAL(FW_HEADER_OK, fw_update_check_header(h, sizeof(h), self->project_name, version, sizeof(version)));
    TEST_ASSERT_EQUAL_STRING(self->version, version);
    TEST_ASSERT_EQUAL(FW_HEADER_WRONG_PROJECT, fw_update_check_header(h, sizeof(h), "alzak", NULL, 0));
    TEST_ASSERT_EQUAL(FW_HEADER_SHORT, fw_update_check_header(h, sizeof(h) - 1, self->project_name, NULL, 0));

    memcpy(bad, h, sizeof(bad));
    bad[0] = 0x00; /* image magic */
    TEST_ASSERT_EQUAL(FW_HEADER_NOT_IMAGE, fw_update_check_header(bad, sizeof(bad), self->project_name, NULL, 0));
    memcpy(bad, h, sizeof(bad));
    bad[offsetof(esp_image_header_t, chip_id)] ^= 0x05;
    TEST_ASSERT_EQUAL(FW_HEADER_WRONG_CHIP, fw_update_check_header(bad, sizeof(bad), self->project_name, NULL, 0));
    memcpy(bad, h, sizeof(bad));
    bad[DESC_OFFSET] ^= 0xff; /* app description magic */
    TEST_ASSERT_EQUAL(FW_HEADER_NOT_IMAGE, fw_update_check_header(bad, sizeof(bad), self->project_name, NULL, 0));
}

TEST_CASE("fw_update: a copy of the running image is written and verified", "[fw_update]")
{
    const size_t len = running_image_len();
    fw_update_t *u = NULL, *second = NULL;
    TEST_ASSERT_EQUAL(ESP_OK, fw_update_begin(len, &u));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, fw_update_begin(len, &second)); /* one at a time */
    TEST_ASSERT_NULL(second);
    TEST_ASSERT_EQUAL(ESP_OK, copy_running(u, len, SIZE_MAX));
    char version[FW_UPDATE_VERSION_MAX + 1] = "";
    TEST_ASSERT_EQUAL(ESP_OK, fw_update_finish(u, version, sizeof(version)));
    TEST_ASSERT_EQUAL_STRING(esp_app_get_description()->version, version);

    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    TEST_ASSERT_EQUAL_PTR(next, esp_ota_get_boot_partition());
    esp_app_desc_t desc;
    TEST_ASSERT_EQUAL(ESP_OK, esp_ota_get_partition_description(next, &desc));
    TEST_ASSERT_EQUAL_STRING(esp_app_get_description()->project_name, desc.project_name);

    TEST_ASSERT_EQUAL(ESP_OK, esp_ota_set_boot_partition(running())); /* boot as before */
    TEST_ASSERT_EQUAL_PTR(running(), esp_ota_get_boot_partition());
}

TEST_CASE("fw_update: a damaged image is rejected and the boot slot stays", "[fw_update]")
{
    const size_t len = running_image_len();
    fw_update_t *u = NULL;
    TEST_ASSERT_EQUAL(ESP_OK, fw_update_begin(len, &u));
    TEST_ASSERT_EQUAL(ESP_OK, copy_running(u, len, len / 2));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_CRC, fw_update_finish(u, NULL, 0));
    TEST_ASSERT_EQUAL_PTR(running(), esp_ota_get_boot_partition());
}

TEST_CASE("fw_update: wrong project, sizes and an early finish", "[fw_update]")
{
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    fw_update_t *u = NULL;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, fw_update_begin(next->size + 1, &u));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, fw_update_begin(FW_UPDATE_HEADER_LEN - 1, &u));
    TEST_ASSERT_NULL(u);

    uint8_t h[FW_UPDATE_HEADER_LEN];
    read_header(h);
    memcpy(&h[DESC_OFFSET + offsetof(esp_app_desc_t, project_name)], "other", 6);
    TEST_ASSERT_EQUAL(ESP_OK, fw_update_begin(COPY_CHUNK, &u));
    TEST_ASSERT_EQUAL(ESP_OK, fw_update_write(u, h, 100)); /* the header arrives in pieces */
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, fw_update_write(u, &h[100], sizeof(h) - 100));
    TEST_ASSERT_EQUAL_STRING("image of another project than Alzak", fw_update_last_reason());
    fw_update_abort(u);

    read_header(h);
    TEST_ASSERT_EQUAL(ESP_OK, fw_update_begin(COPY_CHUNK, &u));
    TEST_ASSERT_EQUAL(ESP_OK, fw_update_write(u, h, sizeof(h)));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, fw_update_write(u, s_zero, COPY_CHUNK - sizeof(h) + 1));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, fw_update_finish(u, NULL, 0)); /* not all bytes arrived */
    TEST_ASSERT_EQUAL_PTR(running(), esp_ota_get_boot_partition());

    TEST_ASSERT_EQUAL(ESP_OK, fw_update_begin(COPY_CHUNK, &u)); /* every path released the update */
    fw_update_abort(u);
}

TEST_CASE("fw_update: info on an image that was not updated", "[fw_update]")
{
    fw_update_info_t info;
    fw_update_info(&info);
    TEST_ASSERT_TRUE(info.updates_accepted); /* unit test switch */
    TEST_ASSERT_EQUAL_STRING(running()->label, info.running);
    TEST_ASSERT_EQUAL_STRING(esp_app_get_description()->version, info.version);
    TEST_ASSERT_FALSE(info.pending_verify);
    fw_update_confirm(true); /* nothing to confirm: must not touch the boot slot */
    TEST_ASSERT_EQUAL_PTR(running(), esp_ota_get_boot_partition());
}
