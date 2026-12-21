#pragma once

/* Internal state shared by the storage source files. Not part of the public API. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "nvs.h"
#include "storage.h"

#define STORAGE_PARTITION_LABEL "audio"
#define STORAGE_SOUND_DIR       STORAGE_MOUNT_POINT "/sounds"
#define STORAGE_CATALOG_PATH    STORAGE_MOUNT_POINT "/catalog"
#define STORAGE_CATALOG_TMP     STORAGE_MOUNT_POINT "/catalog.tmp"

/* LittleFS block (one flash sector) and the payload a file block carries after the CTZ list pointers. */
#define STORAGE_FS_BLOCK         4096u
#define STORAGE_FS_BLOCK_PAYLOAD (STORAGE_FS_BLOCK - 16u)
/* Blocks never handed to uploads: the commit rewrites the catalog (up to 3 blocks) and LittleFS may
 * need a new metadata pair (2 blocks). */
#define STORAGE_FS_RESERVE_BLOCKS 6u

/* Longest file name storage creates in STORAGE_SOUND_DIR: <id>.<gen>.mp3, plus NUL. */
#define STORAGE_NAME_MAX (STORAGE_ID_MAX + 16)

typedef struct {
    storage_sound_t info;
    uint32_t gen; /* the audio data lives in <id>.<gen as 8 lowercase hex digits>.mp3 */
} storage_entry_t;

typedef struct {
    bool initialized;
    bool mounted;      /* LittleFS is mounted and the catalog is loaded */
    nvs_handle_t nvs;
    uint32_t nvs_writes;

    storage_entry_t catalog[STORAGE_MAX_SOUNDS]; /* sorted by id, mirrors STORAGE_CATALOG_PATH */
    size_t count;
    uint32_t next_gen;
    bool sweep_pending; /* a file could not be removed (open by the player): retry later */
    bool info_valid;    /* LittleFS usage: measured, then estimated from file sizes */
    size_t info_total;
    size_t info_used;
    unsigned info_changes; /* estimated changes since the last measurement */

    storage_upload_t *upload;            /* the running upload, NULL if none */
    char upload_name[STORAGE_NAME_MAX];  /* its data file name, which the sweep must keep */
    storage_validate_fn validator;
    void *validator_ctx;
} storage_state_t;

extern storage_state_t g_storage;

/* Lock helpers (storage.c). storage_enter() takes the lock and returns true only after storage_init(). */
bool storage_enter(void);
void storage_lock(void);
void storage_unlock(void);
esp_err_t storage_errno_to_err(int err);

/* NVS (storage_nvs.c) */
esp_err_t storage_nvs_open(void);
void storage_nvs_close(void);

/* Catalog (storage_catalog.c). All *_locked functions need the lock. */
void storage_data_path(char *out, size_t len, const char *id, uint32_t gen);
esp_err_t storage_catalog_load_locked(void);
void storage_catalog_sweep_locked(void);
storage_entry_t *storage_catalog_find_locked(const char *id);
esp_err_t storage_catalog_commit_locked(const storage_entry_t *entry);
esp_err_t storage_catalog_delete_locked(const char *id);
/* Puts entry in place of the sound id (entry may carry a new id) and commits the catalog. */
esp_err_t storage_catalog_replace_locked(const char *id, const storage_entry_t *entry);

/* Id changes (storage_rename.c): at mount, renames a data file found under another id with the
 * generation of entry back to entry's id. False if there is none. */
bool storage_catalog_adopt_locked(const storage_entry_t *entry);

/* File system usage (storage.c). lfs_fs_size() walks the whole file system, so usage is measured
 * once and then estimated from the sizes of added and removed files, measured again every few
 * changes and before any upload is refused. */
esp_err_t storage_fs_usage_locked(size_t *total, size_t *used);
void storage_fs_changed_locked(void); /* unknown change: measure next time */
void storage_fs_adjust_locked(size_t added_bytes, size_t removed_bytes);
size_t storage_fs_capacity_locked(bool measure); /* bytes a new file may take */

/* Upload (storage_upload.c) */
void storage_upload_cut_locked(void);
