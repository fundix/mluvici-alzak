/*
 * Storage tests: the sound library on the real "audio" LittleFS partition (plan §5, §8).
 * Every test starts from and leaves an empty library. Recovery tests: test_storage_recovery.c.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "esp_timer.h"
#include "storage.h"
#include "storage_testing.h"
#include "test_storage_util.h"
#include "test_support.h"
#include "unity.h"

TEST_CASE("storage: upload, get, path, content and delete", "[storage]")
{
    stest_setup();
    const size_t len = stest_phrase_len();
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("tiket", STEST_TIKET, "office", test_phrase_mp3_start, len));
    storage_sound_t s;
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_get("tiket", &s));
    TEST_ASSERT_EQUAL_STRING("tiket", s.id);
    TEST_ASSERT_EQUAL_STRING(STEST_TIKET, s.title);
    TEST_ASSERT_EQUAL_STRING("office", s.category);
    stest_assert_content("tiket", test_phrase_mp3_start, len);
    TEST_ASSERT_EQUAL(1, stest_sound_files());

    char path[STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_path("tiket", path, sizeof(path)));
    TEST_ASSERT_EQUAL(0, strncmp(path, STEST_SOUND_DIR "/tiket.", strlen(STEST_SOUND_DIR "/tiket.")));
    TEST_ASSERT_EQUAL_STRING(".mp3", path + strlen(path) - 4);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, storage_sound_path("tiket", path, 10));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_sound_path("nic", path, sizeof(path)));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_sound_path("../tiket", path, sizeof(path)));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_sound_path(STEST_SOUND_DIR "/tiket", path, sizeof(path)));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_sound_get("nic", &s));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_sound_get("Tiket", &s));

    /* Defaults: title = id, category = default */
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("patek", NULL, NULL, test_phrase_mp3_start, len));
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_get("patek", &s));
    TEST_ASSERT_EQUAL_STRING("patek", s.title);
    TEST_ASSERT_EQUAL_STRING(STORAGE_DEFAULT_CATEGORY, s.category);

    char data_path[STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_path("tiket", data_path, sizeof(data_path)));
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_delete("tiket"));
    TEST_ASSERT_FALSE(stest_file_exists(data_path));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_sound_get("tiket", &s));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_sound_delete("tiket"));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_sound_delete("../patek"));
    TEST_ASSERT_EQUAL(1, stest_sound_files());

    /* The catalog survives a reboot */
    TEST_ASSERT_EQUAL(ESP_OK, storage_test_deinit());
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_get("patek", &s));
    TEST_ASSERT_EQUAL_STRING("patek", s.title);
    stest_assert_content("patek", test_phrase_mp3_start, len);
    stest_teardown();
}

TEST_CASE("storage: upload begin checks arguments, space and concurrency", "[storage]")
{
    stest_setup();
    storage_upload_t *up = (storage_upload_t *)1;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_upload_begin("../x", NULL, NULL, 0, &up));
    TEST_ASSERT_NULL(up);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_upload_begin("Tiket", NULL, NULL, 0, &up));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_upload_begin("tiket", "two\nlines", NULL, 0, &up));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_upload_begin("tiket", "", NULL, 0, &up));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_upload_begin("tiket", NULL, "Office", 0, &up));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_upload_begin("tiket", NULL, NULL, 0, NULL));

    size_t total, used;
    TEST_ASSERT_EQUAL(ESP_OK, storage_fs_info(&total, &used));
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, storage_upload_begin("tiket", NULL, NULL, total, &up));
    TEST_ASSERT_NULL(up);
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, storage_upload_begin("tiket", NULL, NULL, total - used, &up));

    TEST_ASSERT_EQUAL(ESP_OK, storage_upload_begin("tiket", NULL, NULL, 500 * 1024, &up));
    storage_upload_t *second = NULL;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, storage_upload_begin("jiny", NULL, NULL, 0, &second));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, storage_format_sounds());
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_upload_write(up, NULL, 1));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_upload_write(NULL, "x", 1));
    TEST_ASSERT_EQUAL(ESP_OK, storage_upload_write(up, "x", 0));
    /* An empty upload is not a sound */
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, storage_upload_commit(up));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_upload_commit(NULL));
    storage_upload_abort(NULL);

    TEST_ASSERT_EQUAL(ESP_OK, storage_upload_begin("jiny", NULL, NULL, 0, &second));
    storage_upload_abort(second);
    TEST_ASSERT_EQUAL(0, stest_sound_files());
    stest_teardown();
}

typedef struct {
    esp_err_t result;
    int calls;
    char path[STORAGE_PATH_MAX];
    size_t size;
} validator_probe_t;

static esp_err_t probe_validator(const char *path, void *ctx)
{
    validator_probe_t *probe = ctx;
    struct stat st;
    probe->calls++;
    strlcpy(probe->path, path, sizeof(probe->path));
    probe->size = stat(path, &st) == 0 ? (size_t)st.st_size : 0;
    return probe->result;
}

TEST_CASE("storage: validator rejection keeps the old version", "[storage]")
{
    stest_setup();
    const size_t len = stest_phrase_len();
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("tiket", STEST_TIKET, "office", test_phrase_mp3_start, len));
    char old_path[STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_path("tiket", old_path, sizeof(old_path)));

    validator_probe_t probe = {.result = ESP_ERR_NOT_SUPPORTED};
    storage_set_validator(probe_validator, &probe);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, stest_upload_noise("tiket", "dev", 3000, 1));
    TEST_ASSERT_EQUAL(1, probe.calls);
    TEST_ASSERT_EQUAL(3000, probe.size);
    TEST_ASSERT_EQUAL(0, strncmp(probe.path, STEST_SOUND_DIR "/", strlen(STEST_SOUND_DIR "/")));
    TEST_ASSERT_NOT_EQUAL(0, strcmp(probe.path, old_path));
    TEST_ASSERT_FALSE(stest_file_exists(probe.path));

    storage_sound_t s;
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_get("tiket", &s));
    TEST_ASSERT_EQUAL_STRING(STEST_TIKET, s.title);
    TEST_ASSERT_EQUAL_STRING("office", s.category);
    stest_assert_content("tiket", test_phrase_mp3_start, len);
    TEST_ASSERT_EQUAL(1, stest_sound_files());

    /* A rejected new id leaves nothing behind */
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, stest_upload_noise("novy", NULL, 100, 2));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_sound_get("novy", &s));
    TEST_ASSERT_EQUAL(1, stest_sound_files());

    /* An accepted upload replaces the old version, title and category included */
    probe.result = ESP_OK;
    uint8_t noise[3000];
    test_fill_noise(noise, sizeof(noise), 3);
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("tiket", "Nov\xc3\xa1 verze", "dev", noise, sizeof(noise)));
    TEST_ASSERT_EQUAL(3, probe.calls);
    stest_assert_content("tiket", noise, sizeof(noise));
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_get("tiket", &s));
    TEST_ASSERT_EQUAL_STRING("Nov\xc3\xa1 verze", s.title);
    TEST_ASSERT_EQUAL_STRING("dev", s.category);
    TEST_ASSERT_FALSE(stest_file_exists(old_path));
    TEST_ASSERT_EQUAL(1, stest_sound_files());
    stest_teardown();
}

TEST_CASE("storage: abort leaves nothing and keeps the old version", "[storage]")
{
    stest_setup();
    const size_t len = stest_phrase_len();
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("tiket", STEST_TIKET, NULL, test_phrase_mp3_start, len));
    storage_upload_t *up;
    TEST_ASSERT_EQUAL(ESP_OK, storage_upload_begin("tiket", "Jin\xc3\xbd", NULL, 0, &up));
    TEST_ASSERT_EQUAL(2, stest_sound_files());
    TEST_ASSERT_EQUAL(ESP_OK, storage_upload_write(up, test_phrase_mp3_start, 2000));
    storage_upload_abort(up);
    TEST_ASSERT_EQUAL(1, stest_sound_files());
    stest_assert_content("tiket", test_phrase_mp3_start, len);

    TEST_ASSERT_EQUAL(ESP_OK, storage_upload_begin("novy", NULL, NULL, 0, &up));
    TEST_ASSERT_EQUAL(ESP_OK, storage_upload_write(up, test_phrase_mp3_start, 2000));
    storage_upload_abort(up);
    storage_sound_t s;
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_sound_get("novy", &s));
    TEST_ASSERT_EQUAL(1, stest_sound_files());
    stest_teardown();
}

TEST_CASE("storage: full partition during upload keeps the old version", "[storage]")
{
    stest_setup();
    const size_t len = stest_phrase_len();
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("plny", STEST_TIKET, NULL, test_phrase_mp3_start, len));
    size_t total, used_before, used_after;
    TEST_ASSERT_EQUAL(ESP_OK, storage_fs_info(&total, &used_before));

    storage_upload_t *up;
    TEST_ASSERT_EQUAL(ESP_OK, storage_upload_begin("plny", "Nov\xc3\xa1", NULL, 0, &up));
    uint8_t *chunk = malloc(4096);
    TEST_ASSERT_NOT_NULL(chunk);
    test_fill_noise(chunk, 4096, 7);
    esp_err_t err = ESP_OK;
    size_t written = 0;
    while (err == ESP_OK && written <= total) {
        err = storage_upload_write(up, chunk, 4096);
        written += err == ESP_OK ? 4096 : 0;
    }
    free(chunk);
    printf("storage: upload stopped after %u of %u bytes (%u used before)\n", (unsigned)written,
           (unsigned)total, (unsigned)used_before);
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, err);
    TEST_ASSERT_GREATER_THAN(total * 9 / 10, written + used_before);
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, storage_upload_write(up, "x", 1));
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, storage_upload_commit(up));

    storage_sound_t s;
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_get("plny", &s));
    TEST_ASSERT_EQUAL_STRING(STEST_TIKET, s.title);
    stest_assert_content("plny", test_phrase_mp3_start, len);
    TEST_ASSERT_EQUAL(1, stest_sound_files());
    TEST_ASSERT_EQUAL(ESP_OK, storage_fs_info(&total, &used_after));
    TEST_ASSERT_LESS_OR_EQUAL(used_before + 2 * 4096, used_after);

    /* The library still works */
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("po_plnem", NULL, NULL, test_phrase_mp3_start, len));
    stest_assert_content("po_plnem", test_phrase_mp3_start, len);
    stest_teardown();
}

/* 3 sounds in "dev", the other even ids in "office", the other odd ids in "default". */
static const char *limit_category(int i)
{
    return (i == 7 || i == 23 || i == 41) ? "dev" : (i % 2 ? "default" : "office");
}

TEST_CASE("storage: library limit, sorted list and categories", "[storage]")
{
    stest_setup();
    char id[16];
    int64_t slowest = 0, start = esp_timer_get_time();
    for (int i = STORAGE_MAX_SOUNDS - 1; i >= 0; i--) { /* reverse order: the catalog sorts */
        snprintf(id, sizeof(id), "s%02d", i);
        int64_t t = esp_timer_get_time();
        /* 600 bytes: above the LittleFS inline limit, like real sounds */
        TEST_ASSERT_EQUAL(ESP_OK, stest_upload_noise(id, limit_category(i), 600, (uint32_t)i));
        t = esp_timer_get_time() - t;
        slowest = t > slowest ? t : slowest;
    }
    printf("storage: %d uploads took %lld ms, slowest %lld ms\n", STORAGE_MAX_SOUNDS,
           (long long)((esp_timer_get_time() - start) / 1000), (long long)(slowest / 1000));
    storage_upload_t *up = NULL;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, storage_upload_begin("s64", NULL, NULL, 100, &up));
    TEST_ASSERT_NULL(up);
    /* Replacing an existing id is still allowed */
    TEST_ASSERT_EQUAL(ESP_OK, storage_upload_begin("s05", NULL, NULL, 100, &up));
    storage_upload_abort(up);

    static storage_sound_t list[STORAGE_MAX_SOUNDS];
    size_t total;
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_list(list, 10, &total));
    TEST_ASSERT_EQUAL(STORAGE_MAX_SOUNDS, total);
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_list(list, STORAGE_MAX_SOUNDS, &total));
    for (int i = 0; i < STORAGE_MAX_SOUNDS; i++) {
        snprintf(id, sizeof(id), "s%02d", i);
        TEST_ASSERT_EQUAL_STRING(id, list[i].id);
        TEST_ASSERT_EQUAL_STRING(limit_category(i), list[i].category);
        TEST_ASSERT_EQUAL_UINT32(600, list[i].size_bytes);
    }
    size_t fs_total, fs_used;
    TEST_ASSERT_EQUAL(ESP_OK, storage_fs_info(&fs_total, &fs_used));
    printf("storage: %d sounds of 600 bytes use %u bytes\n", STORAGE_MAX_SOUNDS, (unsigned)fs_used);

    char cats[4][STORAGE_CATEGORY_MAX + 1];
    TEST_ASSERT_EQUAL(3, storage_categories(cats, 4));
    TEST_ASSERT_EQUAL_STRING("default", cats[0]);
    TEST_ASSERT_EQUAL_STRING("dev", cats[1]);
    TEST_ASSERT_EQUAL_STRING("office", cats[2]);
    TEST_ASSERT_EQUAL(2, storage_categories(cats, 2));
    TEST_ASSERT_EQUAL_STRING("dev", cats[1]);

    static char ids[STORAGE_MAX_SOUNDS][STORAGE_ID_MAX + 1];
    TEST_ASSERT_EQUAL(STORAGE_MAX_SOUNDS, storage_sound_ids(NULL, ids, STORAGE_MAX_SOUNDS));
    TEST_ASSERT_EQUAL(STORAGE_MAX_SOUNDS, storage_sound_ids("", ids, STORAGE_MAX_SOUNDS));
    TEST_ASSERT_EQUAL(32, storage_sound_ids("office", ids, STORAGE_MAX_SOUNDS));
    TEST_ASSERT_EQUAL_STRING("s00", ids[0]);
    TEST_ASSERT_EQUAL_STRING("s62", ids[31]);
    TEST_ASSERT_EQUAL(29, storage_sound_ids("default", ids, STORAGE_MAX_SOUNDS));
    TEST_ASSERT_EQUAL(2, storage_sound_ids("dev", ids, 2));
    TEST_ASSERT_EQUAL(3, storage_sound_ids("dev", ids, STORAGE_MAX_SOUNDS));
    TEST_ASSERT_EQUAL_STRING("s07", ids[0]);
    TEST_ASSERT_EQUAL_STRING("s23", ids[1]);
    TEST_ASSERT_EQUAL_STRING("s41", ids[2]);
    TEST_ASSERT_EQUAL(0, storage_sound_ids("nic", ids, STORAGE_MAX_SOUNDS));

    /* An emptied category disappears, and there is room again */
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_delete("s07"));
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_delete("s23"));
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_delete("s41"));
    TEST_ASSERT_EQUAL(2, storage_categories(cats, 4));
    TEST_ASSERT_EQUAL_STRING("default", cats[0]);
    TEST_ASSERT_EQUAL_STRING("office", cats[1]);
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload_noise("s64", "dev", 600, 64));

    /* The administrator's format empties the library (faster than 62 deletes in QEMU) */
    TEST_ASSERT_EQUAL(ESP_OK, storage_format_sounds());
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_list(NULL, 0, &total));
    TEST_ASSERT_EQUAL(0, total);
    stest_teardown();
}
