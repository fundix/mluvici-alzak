/* Helpers shared by the storage tests. No test cases here. */
#include "test_storage_util.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "test_support.h"
#include "unity.h"

size_t stest_phrase_len(void)
{
    return (size_t)(test_phrase_mp3_end - test_phrase_mp3_start);
}

esp_err_t stest_upload(const char *id, const char *title, const char *category, const uint8_t *data,
                       size_t len)
{
    storage_upload_t *up = NULL;
    esp_err_t err = storage_upload_begin(id, title, category, len, &up);
    if (err != ESP_OK) {
        return err;
    }
    for (size_t off = 0; off < len; off += 1000) {
        err = storage_upload_write(up, data + off, len - off < 1000 ? len - off : 1000);
        if (err != ESP_OK) {
            storage_upload_abort(up);
            return err;
        }
    }
    return storage_upload_commit(up);
}

esp_err_t stest_upload_noise(const char *id, const char *category, size_t len, uint32_t seed)
{
    uint8_t *data = malloc(len);
    TEST_ASSERT_NOT_NULL(data);
    test_fill_noise(data, len, seed);
    esp_err_t err = stest_upload(id, NULL, category, data, len);
    free(data);
    return err;
}

void stest_assert_content(const char *id, const uint8_t *data, size_t len)
{
    char path[STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_path(id, path, sizeof(path)));
    FILE *f = fopen(path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    uint8_t *buf = malloc(len + 1);
    TEST_ASSERT_NOT_NULL(buf);
    size_t got = fread(buf, 1, len + 1, f);
    fclose(f);
    TEST_ASSERT_EQUAL(len, got);
    TEST_ASSERT_EQUAL_MEMORY(data, buf, len);
    free(buf);
    storage_sound_t s;
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_get(id, &s));
    TEST_ASSERT_EQUAL_UINT32(len, s.size_bytes);
}

bool stest_file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

int stest_sound_files(void)
{
    DIR *dir = opendir(STEST_SOUND_DIR);
    TEST_ASSERT_NOT_NULL(dir);
    int n = 0;
    while (readdir(dir) != NULL) {
        n++;
    }
    closedir(dir);
    return n;
}

void stest_write_file(const char *path, const char *content, const char *mode)
{
    FILE *f = fopen(path, mode);
    TEST_ASSERT_NOT_NULL(f);
    fputs(content, f);
    TEST_ASSERT_EQUAL(0, fclose(f));
}

static void wipe_library(void)
{
    storage_sound_t list[8];
    size_t total;
    do {
        TEST_ASSERT_EQUAL(ESP_OK, storage_sound_list(list, 8, &total));
        for (size_t i = 0; i < total && i < 8; i++) {
            TEST_ASSERT_EQUAL(ESP_OK, storage_sound_delete(list[i].id));
        }
    } while (total > 0);
}

void stest_setup(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_TRUE(storage_sounds_available());
    storage_set_validator(NULL, NULL);
    wipe_library();
    TEST_ASSERT_EQUAL(0, stest_sound_files());
}

void stest_teardown(void)
{
    storage_set_validator(NULL, NULL);
    wipe_library();
    TEST_ASSERT_EQUAL(0, stest_sound_files());
}
