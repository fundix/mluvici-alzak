/*
 * Upload of a sound: stream into a new data generation, validate, then commit by renaming the
 * catalog (storage_catalog.c). The previous version stays intact until that rename.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "esp_log.h"
#include "storage_priv.h"

static const char *TAG = "storage";

struct storage_upload {
    int fd;
    storage_entry_t entry;
    char path[STORAGE_PATH_MAX];
    size_t written;
    size_t capacity; /* bytes this upload may write */
    bool measured;   /* usage was measured while the file was open, so it already counts it */
    esp_err_t error; /* first write error, reported again by commit */
};

/* Ends the running upload without removing its file, as a power loss would (test hook). */
void storage_upload_cut_locked(void)
{
    storage_upload_t *up = g_storage.upload;
    if (up != NULL) {
        close(up->fd);
        free(up);
        g_storage.upload = NULL;
        g_storage.upload_name[0] = '\0';
    }
}

static void upload_finish_locked(storage_upload_t *up, bool remove_file)
{
    if (remove_file && unlink(up->path) != 0 && errno != ENOENT) {
        g_storage.sweep_pending = true;
    }
    if (up->measured) {
        storage_fs_changed_locked();
    }
    if (g_storage.upload == up) {
        g_storage.upload = NULL;
        g_storage.upload_name[0] = '\0';
    }
    free(up);
}

esp_err_t storage_upload_begin(const char *id, const char *title, const char *category,
                               size_t expected_bytes, storage_upload_t **out)
{
    if (out != NULL) {
        *out = NULL;
    }
    if (title == NULL) {
        title = id;
    }
    if (category == NULL) {
        category = STORAGE_DEFAULT_CATEGORY;
    }
    if (out == NULL || !storage_id_valid(id) || !storage_title_valid(title) ||
        !storage_category_valid(category)) {
        return ESP_ERR_INVALID_ARG;
    }
    storage_upload_t *up = calloc(1, sizeof(*up));
    if (up == NULL) {
        return ESP_FAIL; /* out of heap, not out of flash */
    }
    up->fd = -1;
    if (!storage_enter()) {
        free(up);
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ESP_OK;
    if (!g_storage.mounted || g_storage.upload != NULL) {
        err = ESP_ERR_INVALID_STATE;
    } else if (storage_catalog_find_locked(id) == NULL && g_storage.count >= STORAGE_MAX_SOUNDS) {
        err = ESP_ERR_INVALID_SIZE;
    } else {
        if (g_storage.sweep_pending) {
            storage_catalog_sweep_locked();
        }
        /* Both versions must fit: the old one stays until the commit. Measure before refusing. */
        up->capacity = storage_fs_capacity_locked(false);
        if (expected_bytes > up->capacity) {
            up->capacity = storage_fs_capacity_locked(true);
        }
        if (expected_bytes > up->capacity) {
            err = ESP_ERR_NO_MEM;
        }
    }
    if (err == ESP_OK) {
        strlcpy(up->entry.info.id, id, sizeof(up->entry.info.id));
        strlcpy(up->entry.info.title, title, sizeof(up->entry.info.title));
        strlcpy(up->entry.info.category, category, sizeof(up->entry.info.category));
        up->entry.gen = g_storage.next_gen++;
        storage_data_path(up->path, sizeof(up->path), id, up->entry.gen);
        up->fd = open(up->path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (up->fd < 0) {
            err = errno == ENOSPC ? ESP_ERR_NO_MEM : ESP_FAIL;
            ESP_LOGE(TAG, "upload \"%s\": cannot create the file (errno %d)", id, errno);
        } else {
            g_storage.upload = up;
            strlcpy(g_storage.upload_name, strrchr(up->path, '/') + 1, sizeof(g_storage.upload_name));
        }
    }
    storage_unlock();
    if (err != ESP_OK) {
        free(up);
        return err;
    }
    *out = up;
    return ESP_OK;
}

esp_err_t storage_upload_write(storage_upload_t *up, const void *data, size_t len)
{
    if (up == NULL || (data == NULL && len > 0)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (up->error != ESP_OK) {
        return up->error;
    }
    if (len > up->capacity - up->written && !up->measured) {
        /* The estimate says full: measure once. The measurement includes this open file. */
        storage_lock();
        up->measured = true;
        up->capacity = up->written + storage_fs_capacity_locked(true);
        storage_unlock();
    }
    if (len > up->capacity - up->written) {
        ESP_LOGW(TAG, "upload \"%s\": partition full after %u bytes", up->entry.info.id,
                 (unsigned)up->written);
        up->error = ESP_ERR_NO_MEM;
        return up->error;
    }
    const uint8_t *p = data;
    while (len > 0) {
        ssize_t n = write(up->fd, p, len);
        if (n <= 0) {
            up->error = (n < 0 && errno == ENOSPC) ? ESP_ERR_NO_MEM : ESP_FAIL;
            ESP_LOGW(TAG, "upload \"%s\": write failed (errno %d)", up->entry.info.id, errno);
            return up->error;
        }
        p += n;
        len -= (size_t)n;
        up->written += (size_t)n;
    }
    return ESP_OK;
}

esp_err_t storage_upload_commit(storage_upload_t *up)
{
    if (up == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = up->error;
    if (close(up->fd) != 0 && err == ESP_OK) {
        err = errno == ENOSPC ? ESP_ERR_NO_MEM : ESP_FAIL; /* the last block did not fit */
    }
    up->fd = -1;
    if (err == ESP_OK && up->written == 0) {
        err = ESP_ERR_NOT_SUPPORTED; /* an empty file is no sound */
    }
    if (err == ESP_OK) {
        storage_lock();
        storage_validate_fn validate = g_storage.validator;
        void *ctx = g_storage.validator_ctx;
        storage_unlock();
        /* Outside the lock: decoding takes a while and the player must not wait for it. */
        if (validate != NULL) {
            err = validate(up->path, ctx);
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "upload \"%s\" rejected: %s", up->entry.info.id, esp_err_to_name(err));
        }
    }
    storage_lock();
    if (err == ESP_OK) {
        up->entry.info.size_bytes = (uint32_t)up->written;
        err = storage_catalog_commit_locked(&up->entry);
    }
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "stored \"%s\" (%u bytes)", up->entry.info.id, (unsigned)up->entry.info.size_bytes);
    }
    upload_finish_locked(up, err != ESP_OK);
    if (g_storage.sweep_pending && g_storage.mounted) {
        storage_catalog_sweep_locked();
    }
    storage_unlock();
    return err;
}

void storage_upload_abort(storage_upload_t *up)
{
    if (up == NULL) {
        return;
    }
    if (up->fd >= 0) {
        close(up->fd);
    }
    storage_lock();
    upload_finish_locked(up, true);
    storage_unlock();
}
