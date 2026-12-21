/*
 * A sound's new id, title or category without a new upload (storage_sound_update).
 *
 * A new id first renames the data file <old>.<gen>.mp3 to <new>.<gen>.mp3, then commits the
 * catalog. The generation stays, and no two data files share one, so a file whose generation a
 * catalog entry names belongs to that entry under any id: the sweep keeps it and the mount renames
 * it back to the id the catalog names. Power lost between the two steps leaves the sound under its
 * old id.
 */
#include <dirent.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "storage_priv.h"

static const char *TAG = "storage";

static esp_err_t update_locked(const char *id, const char *new_id, const char *title, const char *category)
{
    const storage_entry_t *slot = storage_catalog_find_locked(id);
    if (slot == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    const bool moved = strcmp(id, new_id) != 0;
    if (moved && storage_catalog_find_locked(new_id) != NULL) {
        return ESP_ERR_NOT_ALLOWED;
    }
    if (!moved && (title == NULL || strcmp(title, slot->info.title) == 0) &&
        (category == NULL || strcmp(category, slot->info.category) == 0)) {
        return ESP_OK; /* nothing changes: no flash write */
    }
    storage_entry_t next = *slot;
    strlcpy(next.info.id, new_id, sizeof(next.info.id));
    if (title != NULL) {
        strlcpy(next.info.title, title, sizeof(next.info.title));
    }
    if (category != NULL) {
        strlcpy(next.info.category, category, sizeof(next.info.category));
    }
    char from[STORAGE_PATH_MAX], to[STORAGE_PATH_MAX];
    storage_data_path(from, sizeof(from), id, next.gen);
    storage_data_path(to, sizeof(to), new_id, next.gen);
    if (moved && rename(from, to) != 0) {
        const int e = errno;
        ESP_LOGW(TAG, "cannot rename the data of \"%s\" (errno %d)", id, e); /* EBUSY: it plays */
        return storage_errno_to_err(e);
    }
    const esp_err_t err = storage_catalog_replace_locked(id, &next);
    if (err != ESP_OK) {
        if (moved && rename(to, from) != 0) {
            ESP_LOGW(TAG, "the data of \"%s\" stays under \"%s\" until the next start", id, new_id);
        }
    } else if (moved) {
        ESP_LOGI(TAG, "renamed \"%s\" to \"%s\"", id, new_id);
    } else {
        ESP_LOGI(TAG, "changed title or category of \"%s\"", id);
    }
    return err;
}

esp_err_t storage_sound_update(const char *id, const char *new_id, const char *title, const char *category)
{
    if (!storage_id_valid(id) || (new_id != NULL && !storage_id_valid(new_id)) ||
        (title != NULL && !storage_title_valid(title)) || (category != NULL && !storage_category_valid(category))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!storage_enter()) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ESP_ERR_INVALID_STATE;
    if (g_storage.mounted && g_storage.upload == NULL) {
        err = update_locked(id, new_id != NULL ? new_id : id, title, category);
    }
    storage_unlock();
    return err;
}

bool storage_catalog_adopt_locked(const storage_entry_t *entry)
{
    char suffix[16];
    const size_t suffix_len = (size_t)snprintf(suffix, sizeof(suffix), ".%08" PRIx32 ".mp3", entry->gen);
    char found[STORAGE_NAME_MAX] = "";
    DIR *dir = opendir(STORAGE_SOUND_DIR);
    if (dir == NULL) {
        return false;
    }
    struct dirent *de;
    while (found[0] == '\0' && (de = readdir(dir)) != NULL) {
        const size_t len = strlen(de->d_name);
        char id[STORAGE_ID_MAX + 1];
        if (len <= suffix_len || len - suffix_len > STORAGE_ID_MAX ||
            strcmp(de->d_name + len - suffix_len, suffix) != 0) {
            continue;
        }
        memcpy(id, de->d_name, len - suffix_len);
        id[len - suffix_len] = '\0';
        if (storage_id_valid(id)) {
            strlcpy(found, de->d_name, sizeof(found));
        }
    }
    closedir(dir);
    if (found[0] == '\0') {
        return false;
    }
    char from[sizeof(STORAGE_SOUND_DIR) + STORAGE_NAME_MAX], to[STORAGE_PATH_MAX];
    snprintf(from, sizeof(from), "%s/%s", STORAGE_SOUND_DIR, found);
    storage_data_path(to, sizeof(to), entry->info.id, entry->gen);
    if (rename(from, to) != 0) {
        ESP_LOGW(TAG, "\"%s\": cannot take back its data from %s (errno %d)", entry->info.id, found, errno);
        return false;
    }
    ESP_LOGW(TAG, "\"%s\": an interrupted rename was undone", entry->info.id);
    return true;
}
