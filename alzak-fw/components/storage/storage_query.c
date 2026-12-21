/* Public queries and deletion of the sound library. All answers come from the RAM catalog. */
#include <string.h>
#include "storage_priv.h"

esp_err_t storage_sound_get(const char *id, storage_sound_t *out)
{
    if (out == NULL || !storage_id_valid(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (g_storage.mounted) {
        const storage_entry_t *entry = storage_catalog_find_locked(id);
        err = entry ? ESP_OK : ESP_ERR_NOT_FOUND;
        if (entry) {
            *out = entry->info;
        }
    }
    storage_unlock();
    return err;
}

esp_err_t storage_sound_list(storage_sound_t *out, size_t max, size_t *total)
{
    if (total) {
        *total = 0;
    }
    if (out == NULL && max > 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (g_storage.mounted) {
        for (size_t i = 0; i < g_storage.count && i < max; i++) {
            out[i] = g_storage.catalog[i].info;
        }
        if (total) {
            *total = g_storage.count;
        }
        err = ESP_OK;
    }
    storage_unlock();
    return err;
}

size_t storage_sound_ids(const char *category, char (*ids)[STORAGE_ID_MAX + 1], size_t max)
{
    if (ids == NULL || max == 0 || !storage_enter()) {
        return 0;
    }
    bool all = category == NULL || category[0] == '\0';
    size_t n = 0;
    for (size_t i = 0; g_storage.mounted && i < g_storage.count && n < max; i++) {
        const storage_sound_t *s = &g_storage.catalog[i].info;
        if (all || strcmp(s->category, category) == 0) {
            strlcpy(ids[n++], s->id, STORAGE_ID_MAX + 1);
        }
    }
    storage_unlock();
    return n;
}

size_t storage_categories(char (*out)[STORAGE_CATEGORY_MAX + 1], size_t max)
{
    if (out == NULL || max == 0 || !storage_enter()) {
        return 0;
    }
    size_t n = 0;
    const char *last = NULL;
    while (g_storage.mounted && n < max) {
        const char *next = NULL; /* smallest category after last */
        for (size_t i = 0; i < g_storage.count; i++) {
            const char *c = g_storage.catalog[i].info.category;
            if ((last == NULL || strcmp(c, last) > 0) && (next == NULL || strcmp(c, next) < 0)) {
                next = c;
            }
        }
        if (next == NULL) {
            break;
        }
        strlcpy(out[n++], next, STORAGE_CATEGORY_MAX + 1);
        last = next;
    }
    storage_unlock();
    return n;
}

esp_err_t storage_sound_path(const char *id, char *path, size_t path_len)
{
    if (path == NULL || path_len == 0 || !storage_id_valid(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    path[0] = '\0';
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (g_storage.mounted) {
        const storage_entry_t *entry = storage_catalog_find_locked(id);
        err = ESP_ERR_NOT_FOUND;
        if (entry) {
            char full[STORAGE_PATH_MAX];
            storage_data_path(full, sizeof(full), id, entry->gen);
            err = strlcpy(path, full, path_len) < path_len ? ESP_OK : ESP_ERR_INVALID_SIZE;
            if (err != ESP_OK) {
                path[0] = '\0';
            }
        }
    }
    storage_unlock();
    return err;
}

esp_err_t storage_sound_delete(const char *id)
{
    if (!storage_id_valid(id)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (g_storage.mounted) {
        err = storage_catalog_delete_locked(id);
        if (g_storage.sweep_pending) {
            storage_catalog_sweep_locked();
        }
    }
    storage_unlock();
    return err;
}
