/*
 * Sound library on LittleFS (plan §5 "Uložení").
 *
 *   /audio/catalog               The catalog: one line per sound with id, data generation, size,
 *                                category and title. Its rename is the commit point of every change:
 *                                LittleFS renames atomically, also over the old file.
 *   /audio/catalog.tmp           The next catalog while it is written.
 *   /audio/sounds/<id>.<gen>.mp3 Audio data, gen = 8 lowercase hex digits, the name derived only from
 *                                the validated id. A file belongs to the library only while the
 *                                catalog names its generation. An upload streams into a new
 *                                generation, so the old one stays playable until the commit and
 *                                survives every failure before it.
 * At mount the catalog is read, entries without data are dropped, and everything the catalog does
 * not name is removed (interrupted uploads, replaced generations, the temporary catalog).
 * Generations are unique, so a data file under another id whose generation the catalog names is an
 * interrupted id change: it is kept and renamed back (storage_rename.c).
 * The sound directory holds only data files, which keeps LittleFS metadata small and fast.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_log.h"
#include "storage_priv.h"

static const char *TAG = "storage";

#define CATALOG_MAGIC     "alzak-catalog"
#define CATALOG_VERSION   1
#define CATALOG_MAX_BYTES (16 * 1024) /* 64 lines of at most 167 bytes fit easily */
#define CATALOG_LINE_MAX  200

void storage_data_path(char *out, size_t len, const char *id, uint32_t gen)
{
    snprintf(out, len, "%s/%s.%08" PRIx32 ".mp3", STORAGE_SOUND_DIR, id, gen);
}

static bool parse_gen(const char *s, uint32_t *gen)
{
    uint32_t g = 0;
    for (int i = 0; i < 8; i++) {
        char c = s[i];
        uint32_t v;
        if (c >= '0' && c <= '9') {
            v = (uint32_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            v = (uint32_t)(c - 'a' + 10);
        } else {
            return false;
        }
        g = (g << 4) | v;
    }
    *gen = g;
    return true;
}

/* "<id>.<gen>.mp3" → id and gen. */
static bool parse_data_name(const char *name, char id[STORAGE_ID_MAX + 1], uint32_t *gen)
{
    const char *dot = strchr(name, '.');
    size_t id_len = dot ? (size_t)(dot - name) : 0;
    if (id_len == 0 || id_len > STORAGE_ID_MAX || strlen(dot + 1) != 12 || strcmp(dot + 9, ".mp3") != 0) {
        return false;
    }
    memcpy(id, name, id_len);
    id[id_len] = '\0';
    return storage_id_valid(id) && parse_gen(dot + 1, gen);
}

/* ---- Catalog in RAM, sorted by id ---- */

storage_entry_t *storage_catalog_find_locked(const char *id)
{
    for (size_t i = 0; i < g_storage.count; i++) {
        if (strcmp(g_storage.catalog[i].info.id, id) == 0) {
            return &g_storage.catalog[i];
        }
    }
    return NULL;
}

/* Inserts a copy of entry in id order. NULL if the catalog is full. */
static storage_entry_t *catalog_insert(const storage_entry_t *entry)
{
    if (g_storage.count >= STORAGE_MAX_SOUNDS) {
        return NULL;
    }
    size_t pos = 0;
    while (pos < g_storage.count && strcmp(g_storage.catalog[pos].info.id, entry->info.id) < 0) {
        pos++;
    }
    memmove(&g_storage.catalog[pos + 1], &g_storage.catalog[pos],
            (g_storage.count - pos) * sizeof(storage_entry_t));
    g_storage.count++;
    g_storage.catalog[pos] = *entry;
    return &g_storage.catalog[pos];
}

static void catalog_remove(storage_entry_t *entry)
{
    size_t pos = (size_t)(entry - g_storage.catalog);
    memmove(entry, entry + 1, (g_storage.count - pos - 1) * sizeof(storage_entry_t));
    g_storage.count--;
}

/* ---- Catalog file ---- */

/* "<id> <gen> <size> <category> <title>" */
static bool parse_line(char *line, storage_entry_t *out)
{
    char *field[4];
    char *p = line;
    for (int i = 0; i < 4; i++) {
        char *space = strchr(p, ' ');
        if (space == NULL) {
            return false;
        }
        *space = '\0';
        field[i] = p;
        p = space + 1;
    }
    char *end = NULL;
    errno = 0;
    unsigned long size = strtoul(field[2], &end, 10);
    memset(out, 0, sizeof(*out));
    if (!storage_id_valid(field[0]) || strlen(field[1]) != 8 || !parse_gen(field[1], &out->gen) ||
        field[2][0] < '0' || field[2][0] > '9' || *end != '\0' || errno != 0 || size > UINT32_MAX ||
        !storage_category_valid(field[3]) || !storage_title_valid(p)) {
        return false;
    }
    strlcpy(out->info.id, field[0], sizeof(out->info.id));
    strlcpy(out->info.category, field[3], sizeof(out->info.category));
    strlcpy(out->info.title, p, sizeof(out->info.title));
    out->info.size_bytes = (uint32_t)size;
    return true;
}

/* Parses the catalog text into the RAM catalog. *dirty: some lines were dropped. */
static esp_err_t catalog_parse(char *text, bool *dirty)
{
    char *save = NULL;
    char *line = strtok_r(text, "\n", &save);
    long version = 0;
    if (line != NULL && strncmp(line, CATALOG_MAGIC " ", sizeof(CATALOG_MAGIC)) == 0) {
        version = strtol(line + sizeof(CATALOG_MAGIC), NULL, 10);
    }
    if (version < 1) {
        ESP_LOGE(TAG, "catalog damaged: sounds unavailable, nothing deleted");
        return ESP_ERR_INVALID_VERSION;
    }
    if (version > CATALOG_VERSION) {
        ESP_LOGE(TAG, "catalog format %ld is newer than this firmware: sounds unavailable, nothing deleted",
                 version);
        return ESP_ERR_INVALID_VERSION;
    }
    while ((line = strtok_r(NULL, "\n", &save)) != NULL) {
        storage_entry_t entry;
        if (!parse_line(line, &entry) || storage_catalog_find_locked(entry.info.id) != NULL ||
            catalog_insert(&entry) == NULL) {
            ESP_LOGW(TAG, "dropping a damaged or extra catalog line");
            *dirty = true;
        }
    }
    return ESP_OK;
}

/* Reads STORAGE_CATALOG_PATH into the RAM catalog; a missing catalog is an empty library. */
static esp_err_t catalog_read(bool *dirty)
{
    struct stat st;
    if (stat(STORAGE_CATALOG_PATH, &st) != 0) {
        return errno == ENOENT ? ESP_OK : ESP_FAIL;
    }
    if (st.st_size <= 0 || st.st_size > CATALOG_MAX_BYTES) {
        ESP_LOGE(TAG, "catalog has an implausible size: sounds unavailable, nothing deleted");
        return ESP_ERR_INVALID_SIZE;
    }
    char *text = malloc((size_t)st.st_size + 1);
    if (text == NULL) {
        return ESP_ERR_NO_MEM;
    }
    int fd = open(STORAGE_CATALOG_PATH, O_RDONLY);
    size_t got = 0;
    ssize_t n;
    while (fd >= 0 && got < (size_t)st.st_size && (n = read(fd, text + got, (size_t)st.st_size - got)) > 0) {
        got += (size_t)n;
    }
    if (fd >= 0) {
        close(fd);
    }
    esp_err_t err = ESP_FAIL;
    if (got == (size_t)st.st_size) {
        text[got] = '\0';
        err = catalog_parse(text, dirty);
    }
    free(text);
    return err;
}

static bool write_all(int fd, const char *buf, size_t len)
{
    while (len > 0) {
        ssize_t n = write(fd, buf, len);
        if (n <= 0) {
            return false;
        }
        buf += n;
        len -= (size_t)n;
    }
    return true;
}

/* Writes the RAM catalog to the temporary file and renames it over the catalog: the commit point. */
static esp_err_t catalog_save_locked(void)
{
    int fd = open(STORAGE_CATALOG_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return storage_errno_to_err(errno);
    }
    char buf[512];
    size_t len = (size_t)snprintf(buf, sizeof(buf), "%s %d\n", CATALOG_MAGIC, CATALOG_VERSION);
    bool ok = true;
    for (size_t i = 0; ok && i <= g_storage.count; i++) {
        char line[CATALOG_LINE_MAX];
        int n = 0;
        if (i < g_storage.count) {
            const storage_entry_t *e = &g_storage.catalog[i];
            n = snprintf(line, sizeof(line), "%s %08" PRIx32 " %" PRIu32 " %s %s\n", e->info.id, e->gen,
                         e->info.size_bytes, e->info.category, e->info.title);
        }
        if (i == g_storage.count || len + (size_t)n > sizeof(buf)) {
            ok = write_all(fd, buf, len); /* flush */
            len = 0;
        }
        memcpy(buf + len, line, (size_t)n);
        len += (size_t)n;
    }
    int err = ok ? 0 : (errno ? errno : EIO);
    if (close(fd) != 0 && err == 0) {
        err = errno;
    }
    if (err == 0 && rename(STORAGE_CATALOG_TMP, STORAGE_CATALOG_PATH) != 0) {
        err = errno;
    }
    if (err != 0) {
        unlink(STORAGE_CATALOG_TMP);
        ESP_LOGE(TAG, "writing the catalog failed (errno %d)", err);
        return storage_errno_to_err(err);
    }
    return ESP_OK;
}

/* ---- Clean-up ---- */

static bool is_leftover(const char *name)
{
    if (name[0] == '.' || (g_storage.upload != NULL && strcmp(name, g_storage.upload_name) == 0)) {
        return false;
    }
    char id[STORAGE_ID_MAX + 1];
    uint32_t gen = 0;
    if (!parse_data_name(name, id, &gen)) {
        return true; /* a name storage never creates */
    }
    const storage_entry_t *entry = storage_catalog_find_locked(id);
    if (entry != NULL && entry->gen == gen) {
        return false;
    }
    for (size_t i = 0; i < g_storage.count; i++) {
        if (g_storage.catalog[i].gen == gen) {
            return false; /* an id change that could not be undone: the next mount adopts it */
        }
    }
    return true;
}

void storage_catalog_sweep_locked(void)
{
    char path[sizeof(STORAGE_SOUND_DIR) + 1 + 256];
    bool failed = false;
    /* LittleFS keeps an open directory consistent when entries are removed; repeat to be safe. */
    for (int pass = 0; pass < 4; pass++) {
        DIR *dir = opendir(STORAGE_SOUND_DIR);
        if (dir == NULL) {
            failed = true;
            break;
        }
        int removed = 0;
        struct dirent *de;
        while ((de = readdir(dir)) != NULL) {
            if (!is_leftover(de->d_name)) {
                continue;
            }
            snprintf(path, sizeof(path), "%s/%s", STORAGE_SOUND_DIR, de->d_name);
            if (de->d_type == DT_DIR) {
                ESP_LOGW(TAG, "unexpected directory %s left in place", path);
            } else if (unlink(path) == 0) {
                ESP_LOGI(TAG, "removed leftover %s", de->d_name);
                removed++;
            } else {
                ESP_LOGW(TAG, "cannot remove %s yet (errno %d)", de->d_name, errno);
                failed = true;
            }
        }
        closedir(dir);
        if (removed == 0) {
            break;
        }
        storage_fs_changed_locked();
    }
    g_storage.sweep_pending = failed;
}

esp_err_t storage_catalog_load_locked(void)
{
    g_storage.count = 0;
    g_storage.next_gen = 1;
    g_storage.sweep_pending = false;
    storage_fs_changed_locked();
    if (mkdir(STORAGE_SOUND_DIR, 0755) != 0 && errno != EEXIST) {
        return storage_errno_to_err(errno);
    }
    if (unlink(STORAGE_CATALOG_TMP) == 0) {
        ESP_LOGI(TAG, "removed an unfinished catalog");
    }
    bool dirty = false;
    esp_err_t err = catalog_read(&dirty);
    if (err != ESP_OK) {
        g_storage.count = 0;
        return err;
    }
    /* Which catalog entries have their data file? */
    bool present[STORAGE_MAX_SOUNDS] = {false};
    uint32_t max_gen = 0;
    DIR *dir = opendir(STORAGE_SOUND_DIR);
    if (dir == NULL) {
        g_storage.count = 0;
        return ESP_FAIL;
    }
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        char id[STORAGE_ID_MAX + 1];
        uint32_t gen;
        if (parse_data_name(de->d_name, id, &gen)) {
            max_gen = gen > max_gen ? gen : max_gen;
            const storage_entry_t *entry = storage_catalog_find_locked(id);
            if (entry != NULL && entry->gen == gen) {
                present[entry - g_storage.catalog] = true;
            }
        }
    }
    closedir(dir);
    for (size_t i = g_storage.count; i-- > 0;) {
        storage_entry_t *entry = &g_storage.catalog[i];
        max_gen = entry->gen > max_gen ? entry->gen : max_gen;
        if (!present[i] && !storage_catalog_adopt_locked(entry)) {
            ESP_LOGW(TAG, "dropping \"%s\": audio data missing", entry->info.id);
            catalog_remove(entry);
            dirty = true;
        }
    }
    g_storage.next_gen = max_gen + 1;
    if (dirty && catalog_save_locked() != ESP_OK) {
        ESP_LOGW(TAG, "could not rewrite the catalog, keeping the old one");
    }
    storage_catalog_sweep_locked();
    return ESP_OK;
}

/* ---- Changes ---- */

/* Removes a data file; false if it stays for now (open by the player, removed later). */
static bool remove_data(const char *id, uint32_t gen)
{
    char path[STORAGE_PATH_MAX];
    storage_data_path(path, sizeof(path), id, gen);
    if (unlink(path) != 0 && errno != ENOENT) {
        g_storage.sweep_pending = true;
        return false;
    }
    return true;
}

esp_err_t storage_catalog_commit_locked(const storage_entry_t *entry)
{
    storage_entry_t *slot = storage_catalog_find_locked(entry->info.id);
    storage_entry_t old = {0};
    if (slot != NULL) {
        old = *slot;
        *slot = *entry;
    } else if (catalog_insert(entry) == NULL) {
        return ESP_ERR_INVALID_SIZE;
    }
    esp_err_t err = catalog_save_locked();
    if (err != ESP_OK) {
        /* The catalog on flash is unchanged: undo the change in RAM. */
        if (slot != NULL) {
            *slot = old;
        } else {
            catalog_remove(storage_catalog_find_locked(entry->info.id));
        }
        return err;
    }
    size_t removed = 0;
    if (slot != NULL && old.gen != entry->gen && remove_data(entry->info.id, old.gen)) {
        removed = old.info.size_bytes;
    }
    storage_fs_adjust_locked(entry->info.size_bytes, removed);
    return ESP_OK;
}

esp_err_t storage_catalog_replace_locked(const char *id, const storage_entry_t *entry)
{
    storage_entry_t *slot = storage_catalog_find_locked(id);
    if (slot == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    const storage_entry_t old = *slot;
    catalog_remove(slot);
    catalog_insert(entry); /* cannot fail: one entry was just removed */
    esp_err_t err = catalog_save_locked();
    if (err != ESP_OK) {
        /* The catalog on flash is unchanged: undo the change in RAM. */
        catalog_remove(storage_catalog_find_locked(entry->info.id));
        catalog_insert(&old);
    }
    return err;
}

esp_err_t storage_catalog_delete_locked(const char *id)
{
    storage_entry_t *slot = storage_catalog_find_locked(id);
    if (slot == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    storage_entry_t old = *slot;
    catalog_remove(slot);
    esp_err_t err = catalog_save_locked();
    if (err != ESP_OK) {
        catalog_insert(&old);
        return err;
    }
    storage_fs_adjust_locked(0, remove_data(old.info.id, old.gen) ? old.info.size_bytes : 0);
    ESP_LOGI(TAG, "deleted \"%s\"", id);
    return ESP_OK;
}
