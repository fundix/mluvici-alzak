/*
 * Storage core: init, lock, LittleFS mount and the explicit format (plan §5).
 * LittleFS is formatted automatically only when the partition is blank (first boot).
 */
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "storage_priv.h"
#include "storage_testing.h"

static const char *TAG = "storage";

storage_state_t g_storage;

static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;

void storage_lock(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

void storage_unlock(void)
{
    xSemaphoreGive(s_lock);
}

bool storage_enter(void)
{
    if (s_lock == NULL) {
        return false;
    }
    storage_lock();
    if (!g_storage.initialized) {
        storage_unlock();
        return false;
    }
    return true;
}

esp_err_t storage_errno_to_err(int err)
{
    switch (err) {
    case ENOSPC:
        return ESP_ERR_NO_MEM;
    case EBUSY:
        return ESP_ERR_INVALID_STATE;
    case ENOENT:
        return ESP_ERR_NOT_FOUND;
    default:
        return ESP_FAIL;
    }
}

/* True if the first two blocks (the LittleFS superblock pair) were never written. */
static bool partition_blank(const esp_partition_t *part)
{
    uint32_t buf[64];
    size_t check = 2 * STORAGE_FS_BLOCK;
    if (check > part->size) {
        check = part->size;
    }
    for (size_t off = 0; off < check; off += sizeof(buf)) {
        if (esp_partition_read(part, off, buf, sizeof(buf)) != ESP_OK) {
            return false;
        }
        for (size_t i = 0; i < sizeof(buf) / sizeof(buf[0]); i++) {
            if (buf[i] != UINT32_MAX) {
                return false;
            }
        }
    }
    return true;
}

static esp_err_t register_fs(void)
{
    const esp_vfs_littlefs_conf_t conf = {
        .base_path = STORAGE_MOUNT_POINT,
        .partition_label = STORAGE_PARTITION_LABEL,
        .format_if_mount_failed = false, /* plan §5: never format a damaged file system on its own */
    };
    return esp_vfs_littlefs_register(&conf);
}

static void unregister_fs(void)
{
    esp_err_t err = esp_vfs_littlefs_unregister(STORAGE_PARTITION_LABEL);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "unmount failed: %s", esp_err_to_name(err));
    }
    g_storage.mounted = false;
    g_storage.count = 0;
}

/* Loads the catalog of a freshly mounted file system; unmounts again if that fails. */
static esp_err_t load_mounted(void)
{
    esp_err_t err = storage_catalog_load_locked();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sound library unreadable (%s): sounds unavailable", esp_err_to_name(err));
        unregister_fs();
        return err;
    }
    g_storage.mounted = true;
    return ESP_OK;
}

static void mount_sounds_locked(void)
{
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY,
                                                           STORAGE_PARTITION_LABEL);
    if (part == NULL) {
        ESP_LOGE(TAG, "partition \"%s\" not found: sounds unavailable", STORAGE_PARTITION_LABEL);
        return;
    }
    esp_err_t err = register_fs();
    if (err == ESP_FAIL && partition_blank(part)) {
        ESP_LOGW(TAG, "sound partition is blank (first boot): formatting LittleFS");
        err = esp_littlefs_format(STORAGE_PARTITION_LABEL);
        if (err == ESP_OK) {
            err = register_fs();
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cannot mount the sound partition (%s): sounds unavailable. Not formatting "
                 "automatically; the administrator can format it.", esp_err_to_name(err));
        return;
    }
    if (load_mounted() == ESP_OK) {
        size_t total = 0, used = 0;
        storage_fs_usage_locked(&total, &used);
        ESP_LOGI(TAG, "sound library: %u sounds, %u of %u bytes used", (unsigned)g_storage.count,
                 (unsigned)used, (unsigned)total);
    }
}

esp_err_t storage_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }
    storage_lock();
    if (g_storage.initialized) {
        storage_unlock();
        return ESP_OK;
    }
    esp_err_t err = storage_nvs_open();
    if (err == ESP_OK) {
        mount_sounds_locked();
        g_storage.initialized = true;
    }
    storage_unlock();
    return err;
}

bool storage_sounds_available(void)
{
    if (!storage_enter()) {
        return false;
    }
    bool mounted = g_storage.mounted;
    storage_unlock();
    return mounted;
}

esp_err_t storage_format_sounds(void)
{
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (g_storage.upload != NULL) {
        storage_unlock();
        return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGW(TAG, "formatting the sound library on request");
    bool was_mounted = g_storage.mounted;
    g_storage.mounted = false;
    g_storage.count = 0;
    storage_fs_changed_locked();
    /* Formatting a mounted partition unmounts, formats and mounts it again. */
    esp_err_t err = esp_littlefs_format(STORAGE_PARTITION_LABEL);
    if (err == ESP_OK && !was_mounted) {
        err = register_fs();
    }
    if (err == ESP_OK) {
        err = load_mounted();
    } else {
        ESP_LOGE(TAG, "format failed: %s", esp_err_to_name(err));
        if (was_mounted) {
            unregister_fs();
        }
    }
    storage_unlock();
    return err;
}

esp_err_t storage_fs_info(size_t *total_bytes, size_t *used_bytes)
{
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (g_storage.mounted) {
        err = storage_fs_usage_locked(total_bytes, used_bytes);
    }
    storage_unlock();
    return err;
}

#define USAGE_MEASURE_EVERY 16 /* estimated changes before the next real measurement */

esp_err_t storage_fs_usage_locked(size_t *total, size_t *used)
{
    if (!g_storage.info_valid) {
        esp_err_t err = esp_littlefs_info(STORAGE_PARTITION_LABEL, &g_storage.info_total, &g_storage.info_used);
        if (err != ESP_OK) {
            return err;
        }
        g_storage.info_valid = true;
        g_storage.info_changes = 0;
    }
    if (total) {
        *total = g_storage.info_total;
    }
    if (used) {
        *used = g_storage.info_used;
    }
    return ESP_OK;
}

void storage_fs_changed_locked(void)
{
    g_storage.info_valid = false;
}

/* Whole blocks a file of size bytes occupies. */
static size_t file_bytes_on_flash(size_t size)
{
    return (size + STORAGE_FS_BLOCK_PAYLOAD - 1) / STORAGE_FS_BLOCK_PAYLOAD * STORAGE_FS_BLOCK;
}

void storage_fs_adjust_locked(size_t added_bytes, size_t removed_bytes)
{
    if (!g_storage.info_valid) {
        return;
    }
    if (++g_storage.info_changes >= USAGE_MEASURE_EVERY) {
        g_storage.info_valid = false;
        return;
    }
    size_t used = g_storage.info_used + file_bytes_on_flash(added_bytes);
    size_t freed = file_bytes_on_flash(removed_bytes);
    used = used > freed ? used - freed : 0;
    g_storage.info_used = used < g_storage.info_total ? used : g_storage.info_total;
}

size_t storage_fs_capacity_locked(bool measure)
{
    size_t total = 0, used = 0;
    if (measure) {
        storage_fs_changed_locked();
    }
    if (storage_fs_usage_locked(&total, &used) != ESP_OK || used > total) {
        return 0;
    }
    size_t free_blocks = (total - used) / STORAGE_FS_BLOCK;
    if (free_blocks <= STORAGE_FS_RESERVE_BLOCKS) {
        return 0;
    }
    return (free_blocks - STORAGE_FS_RESERVE_BLOCKS) * STORAGE_FS_BLOCK_PAYLOAD;
}

void storage_set_validator(storage_validate_fn fn, void *ctx)
{
    if (s_lock != NULL) {
        storage_lock();
    }
    g_storage.validator = fn;
    g_storage.validator_ctx = ctx;
    if (s_lock != NULL) {
        storage_unlock();
    }
}

/* ---- Test hooks (storage_testing.h) ---- */

esp_err_t storage_test_deinit(void)
{
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    storage_upload_cut_locked();
    if (g_storage.mounted) {
        unregister_fs();
    }
    storage_nvs_close();
    memset(&g_storage, 0, sizeof(g_storage));
    storage_unlock();
    return ESP_OK;
}

uint32_t storage_test_nvs_writes(void)
{
    return g_storage.nvs_writes;
}
