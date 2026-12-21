/*
 * Storage tests: a new id, title or category without a new upload (storage_rename.c) on the real
 * "audio" LittleFS partition, including an id change cut short by a power loss. Leaves the library empty.
 */
#include <stdio.h>
#include <string.h>
#include "storage.h"
#include "storage_testing.h"
#include "test_storage_util.h"
#include "test_support.h"
#include "unity.h"

#define SMIDOVINA "\xc5\xa0m\xc3\xad" "dovina" /* Šmídovina */
#define NOVA      "Nov\xc3\xa1"                /* Nová */

TEST_CASE("storage: update gives a new id, title and category", "[storage]")
{
    stest_setup();
    const size_t len = stest_phrase_len();
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("take_094108", NULL, "takes", test_phrase_mp3_start, len));
    char before[STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_path("take_094108", before, sizeof(before)));

    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_update("take_094108", "smidovina", SMIDOVINA, "office"));
    storage_sound_t s;
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_sound_get("take_094108", &s));
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_get("smidovina", &s));
    TEST_ASSERT_EQUAL_STRING(SMIDOVINA, s.title);
    TEST_ASSERT_EQUAL_STRING("office", s.category);
    TEST_ASSERT_EQUAL(len, s.size_bytes);
    char after[STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_path("smidovina", after, sizeof(after)));
    TEST_ASSERT_EQUAL_STRING(strchr(before, '.'), strchr(after, '.')); /* same generation */
    TEST_ASSERT_FALSE(stest_file_exists(before));
    TEST_ASSERT_EQUAL(1, stest_sound_files());
    stest_assert_content("smidovina", test_phrase_mp3_start, len);

    /* the title alone, then the same values again (nothing to write) */
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_update("smidovina", NULL, NOVA, NULL));
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_update("smidovina", "smidovina", NOVA, "office"));
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_get("smidovina", &s));
    TEST_ASSERT_EQUAL_STRING(NOVA, s.title);
    TEST_ASSERT_EQUAL_STRING("office", s.category);

    /* the change survives a reboot */
    TEST_ASSERT_EQUAL(ESP_OK, storage_test_deinit());
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_get("smidovina", &s));
    TEST_ASSERT_EQUAL_STRING(NOVA, s.title);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_sound_get("take_094108", &s));
    TEST_ASSERT_EQUAL(1, stest_sound_files());
    stest_assert_content("smidovina", test_phrase_mp3_start, len);
    stest_teardown();
}

TEST_CASE("storage: update checks arguments, conflicts, uploads and open files", "[storage]")
{
    stest_setup();
    const size_t len = stest_phrase_len();
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("tiket", STEST_TIKET, "office", test_phrase_mp3_start, len));
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("patek", NULL, NULL, test_phrase_mp3_start, len));

    char long_title[STORAGE_TITLE_MAX + 2];
    memset(long_title, 'a', STORAGE_TITLE_MAX + 1);
    long_title[STORAGE_TITLE_MAX + 1] = '\0';
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_sound_update("../tiket", "x", NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_sound_update("tiket", "Tiket", NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_sound_update("tiket", "a/b", NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_sound_update("tiket", NULL, "", NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_sound_update("tiket", NULL, long_title, NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_sound_update("tiket", NULL, "a\nb", NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_sound_update("tiket", NULL, NULL, "Office"));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_sound_update("nic", "novy", NULL, NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_ALLOWED, storage_sound_update("tiket", "patek", NULL, NULL));

    /* no change while an upload runs */
    storage_upload_t *up;
    TEST_ASSERT_EQUAL(ESP_OK, storage_upload_begin("novy", NULL, NULL, 0, &up));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, storage_sound_update("tiket", "tiket2", NULL, NULL));
    storage_upload_abort(up);

    /* the player holds the file open: LittleFS refuses the rename and nothing changes */
    char path[STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_path("tiket", path, sizeof(path)));
    FILE *f = fopen(path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, storage_sound_update("tiket", "tiket2", NULL, NULL));
    fclose(f);

    storage_sound_t s;
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_get("tiket", &s));
    TEST_ASSERT_EQUAL_STRING(STEST_TIKET, s.title);
    TEST_ASSERT_EQUAL_STRING("office", s.category);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_sound_get("tiket2", &s));
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_get("patek", &s));
    TEST_ASSERT_EQUAL(2, stest_sound_files());
    stest_assert_content("tiket", test_phrase_mp3_start, len);
    stest_teardown();
}

TEST_CASE("storage: an id change cut by a power loss keeps the sound", "[storage]")
{
    stest_setup();
    const size_t len = stest_phrase_len();
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("tiket", STEST_TIKET, "office", test_phrase_mp3_start, len));
    TEST_ASSERT_EQUAL(ESP_OK, stest_upload("patek", NULL, NULL, test_phrase_mp3_start, len / 2));
    char path[STORAGE_PATH_MAX], moved[STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_path("tiket", path, sizeof(path)));

    /* The data file has its new name, the catalog not yet: the moment between the two steps. */
    snprintf(moved, sizeof(moved), "%s/smidovina%s", STEST_SOUND_DIR, strchr(path, '.'));
    TEST_ASSERT_EQUAL(0, rename(path, moved));
    TEST_ASSERT_EQUAL(ESP_OK, storage_test_deinit());

    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    storage_sound_t s;
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_get("tiket", &s));
    TEST_ASSERT_EQUAL_STRING(STEST_TIKET, s.title);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_sound_get("smidovina", &s));
    TEST_ASSERT_TRUE(stest_file_exists(path));
    TEST_ASSERT_FALSE(stest_file_exists(moved));
    TEST_ASSERT_EQUAL(2, stest_sound_files());
    stest_assert_content("tiket", test_phrase_mp3_start, len);
    stest_assert_content("patek", test_phrase_mp3_start, len / 2);

    /* and the rename works afterwards */
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_update("tiket", "smidovina", NULL, NULL));
    stest_assert_content("smidovina", test_phrase_mp3_start, len);
    stest_teardown();
}
