/*
 * Storage tests: recovery after a power loss, a catalog this firmware cannot read, and
 * concurrent access. Runs on the real "audio" LittleFS partition and leaves it empty.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_littlefs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "storage.h"
#include "storage_testing.h"
#include "test_storage_util.h"
#include "test_support.h"
#include "unity.h"

static char *read_text(const char *path)
{
    FILE *f = fopen(path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    char *buf = calloc(1, 16 * 1024);
    TEST_ASSERT_NOT_NULL(buf);
    fread(buf, 1, 16 * 1024 - 1, f);
    fclose(f);
    return buf;
}

TEST_CASE("storage: power loss leftovers are removed at init", "[storage]")
{
    stest_setup();
    const size_t len = stest_phrase_len();
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("tiket", STEST_TIKET, "office", test_phrase_mp3_start, len));
    char path[STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_path("tiket", path, sizeof(path)));

    /* Crash points: an unfinished catalog, a replaced generation not yet removed, orphan data,
     * foreign files, a catalog line whose data is missing and a damaged catalog line. */
    static const char *const leftovers[] = {
        STORAGE_MOUNT_POINT "/catalog.tmp", STEST_SOUND_DIR "/tiket.00000000.mp3",
        STEST_SOUND_DIR "/ghost.0000abcd.mp3", STEST_SOUND_DIR "/junk.txt", STEST_SOUND_DIR "/README",
    };
    for (size_t i = 0; i < sizeof(leftovers) / sizeof(leftovers[0]); i++) {
        stest_write_file(leftovers[i], "leftover", "wb");
    }
    stest_write_file(STEST_CATALOG, "novy 00000064 100 dev Nova\nthis is not a catalog line\n", "ab");

    /* An upload cut off by the power loss */
    storage_upload_t *up;
    TEST_ASSERT_EQUAL(ESP_OK, storage_upload_begin("tiket", "Nov\xc3\xa1", "dev", 0, &up));
    TEST_ASSERT_EQUAL(ESP_OK, storage_upload_write(up, test_phrase_mp3_start, 3000));
    TEST_ASSERT_EQUAL(1 + 4 + 1, stest_sound_files());
    TEST_ASSERT_EQUAL(ESP_OK, storage_test_deinit()); /* frees up */

    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_TRUE(storage_sounds_available());
    TEST_ASSERT_EQUAL(1, stest_sound_files());
    for (size_t i = 0; i < sizeof(leftovers) / sizeof(leftovers[0]); i++) {
        TEST_ASSERT_FALSE(stest_file_exists(leftovers[i]));
    }
    char *catalog = read_text(STEST_CATALOG);
    TEST_ASSERT_NOT_NULL(strstr(catalog, "tiket "));
    TEST_ASSERT_NULL(strstr(catalog, "novy"));
    TEST_ASSERT_NULL(strstr(catalog, "this is not"));
    free(catalog);

    size_t total;
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_list(NULL, 0, &total));
    TEST_ASSERT_EQUAL(1, total);
    storage_sound_t s;
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_get("tiket", &s));
    TEST_ASSERT_EQUAL_STRING(STEST_TIKET, s.title);
    TEST_ASSERT_EQUAL_STRING("office", s.category);
    char after[STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_path("tiket", after, sizeof(after)));
    TEST_ASSERT_EQUAL_STRING(path, after);
    stest_assert_content("tiket", test_phrase_mp3_start, len);

    /* New uploads get fresh generations */
    uint8_t noise[1500];
    test_fill_noise(noise, sizeof(noise), 9);
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("tiket", NULL, NULL, noise, sizeof(noise)));
    stest_assert_content("tiket", noise, sizeof(noise));
    TEST_ASSERT_EQUAL(1, stest_sound_files());
    stest_teardown();
}

static esp_err_t mount_directly(void)
{
    const esp_vfs_littlefs_conf_t conf = {.base_path = STORAGE_MOUNT_POINT, .partition_label = "audio"};
    return esp_vfs_littlefs_register(&conf);
}

TEST_CASE("storage: unreadable catalog deletes nothing", "[storage]")
{
    stest_setup();
    const size_t len = stest_phrase_len();
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("tiket", STEST_TIKET, "office", test_phrase_mp3_start, len));
    char path[STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_path("tiket", path, sizeof(path)));
    char *original = read_text(STEST_CATALOG);

    /* A catalog from a newer firmware (e.g. after an OTA rollback) */
    stest_write_file(STEST_CATALOG, "alzak-catalog 2\nsomething new\n", "wb");
    TEST_ASSERT_EQUAL(ESP_OK, storage_test_deinit());
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_FALSE(storage_sounds_available());
    storage_sound_t s;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, storage_sound_get("tiket", &s));

    /* Nothing was deleted: the data and the newer catalog are still there */
    TEST_ASSERT_EQUAL(ESP_OK, storage_test_deinit());
    TEST_ASSERT_EQUAL(ESP_OK, mount_directly());
    TEST_ASSERT_TRUE(stest_file_exists(path));
    char *now = read_text(STEST_CATALOG);
    TEST_ASSERT_EQUAL_STRING("alzak-catalog 2\nsomething new\n", now);
    free(now);

    /* A damaged header is treated the same way */
    stest_write_file(STEST_CATALOG, "garbage\n", "wb");
    TEST_ASSERT_EQUAL(ESP_OK, esp_vfs_littlefs_unregister("audio"));
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_FALSE(storage_sounds_available());

    /* Restoring the catalog brings the sound back */
    TEST_ASSERT_EQUAL(ESP_OK, storage_test_deinit());
    TEST_ASSERT_EQUAL(ESP_OK, mount_directly());
    TEST_ASSERT_TRUE(stest_file_exists(path));
    stest_write_file(STEST_CATALOG, original, "wb");
    free(original);
    TEST_ASSERT_EQUAL(ESP_OK, esp_vfs_littlefs_unregister("audio"));
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_TRUE(storage_sounds_available());
    stest_assert_content("tiket", test_phrase_mp3_start, len);
    stest_teardown();
}

static volatile bool s_stop;
static volatile int s_reader_errors;
static volatile int s_reader_loops;

static void reader_task(void *arg)
{
    SemaphoreHandle_t done = arg;
    char ids[4][STORAGE_ID_MAX + 1];
    char path[STORAGE_PATH_MAX];
    storage_sound_t s;
    while (!s_stop) {
        size_t n = storage_sound_ids(NULL, ids, 4);
        for (size_t i = 0; i < n; i++) {
            esp_err_t err = storage_sound_path(ids[i], path, sizeof(path));
            if (err != ESP_OK && err != ESP_ERR_NOT_FOUND) {
                s_reader_errors++;
            }
            err = storage_sound_get(ids[i], &s);
            if ((err != ESP_OK && err != ESP_ERR_NOT_FOUND) || (err == ESP_OK && strcmp(s.id, ids[i]) != 0)) {
                s_reader_errors++;
            }
        }
        s_reader_loops++;
        vTaskDelay(1);
    }
    xSemaphoreGive(done);
    vTaskDelete(NULL);
}

TEST_CASE("storage: concurrent readers during uploads and deletes", "[storage]")
{
    stest_setup();
    SemaphoreHandle_t done = xSemaphoreCreateBinary();
    TEST_ASSERT_NOT_NULL(done);
    s_stop = false;
    s_reader_errors = 0;
    s_reader_loops = 0;
    TEST_ASSERT_EQUAL(pdPASS, xTaskCreate(reader_task, "storage_reader", 4096, done, 5, NULL));
    char id[8];
    for (int i = 0; i < 6; i++) {
        snprintf(id, sizeof(id), "c%d", i % 3);
        TEST_ASSERT_EQUAL(ESP_OK, stest_upload(id, NULL, NULL, test_phrase_mp3_start, stest_phrase_len()));
        if (i >= 3) {
            TEST_ASSERT_EQUAL(ESP_OK, storage_sound_delete(id));
        }
    }
    s_stop = true;
    TEST_ASSERT_EQUAL(pdTRUE, xSemaphoreTake(done, pdMS_TO_TICKS(2000)));
    vSemaphoreDelete(done);
    TEST_ASSERT_EQUAL(0, s_reader_errors);
    TEST_ASSERT_GREATER_THAN(0, s_reader_loops);
    stest_teardown();
}
