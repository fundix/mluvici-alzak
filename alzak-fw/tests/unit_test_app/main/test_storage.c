/*
 * Storage tests: init and mount rules, settings, Wi-Fi credentials, secrets and validation.
 * The sound library is tested in test_storage_sounds.c. Runs on the real "audio" partition.
 */
#include <stdio.h>
#include <string.h>
#include "esp_partition.h"
#include "nvs.h"
#include "sdkconfig.h"
#include "storage.h"
#include "storage_testing.h"
#include "unity.h"

static const esp_partition_t *audio_partition(void)
{
    const esp_partition_t *part =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "audio");
    TEST_ASSERT_NOT_NULL(part);
    return part;
}

/* Removes every value storage keeps in NVS, so the next read sees the defaults. */
static void erase_nvs_namespace(void)
{
    nvs_handle_t h;
    TEST_ASSERT_EQUAL(ESP_OK, nvs_open("alzak", NVS_READWRITE, &h));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_erase_all(h));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_commit(h));
    nvs_close(h);
}

static bool nvs_key_exists(const char *key)
{
    nvs_handle_t h;
    TEST_ASSERT_EQUAL(ESP_OK, nvs_open("alzak", NVS_READONLY, &h));
    nvs_type_t type;
    bool found = nvs_find_key(h, key, &type) == ESP_OK;
    nvs_close(h);
    return found;
}

TEST_CASE("storage: blank partition is formatted at init, init is idempotent", "[storage]")
{
    const esp_partition_t *part = audio_partition();
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_EQUAL(ESP_OK, storage_test_deinit());
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_erase_range(part, 0, part->size));

    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_TRUE(storage_sounds_available());
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_TRUE(storage_sounds_available());

    size_t total = 1, used = 0;
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_list(NULL, 0, &total));
    TEST_ASSERT_EQUAL(0, total);
    TEST_ASSERT_EQUAL(ESP_OK, storage_fs_info(&total, &used));
    TEST_ASSERT_EQUAL(part->size, total);
    TEST_ASSERT_LESS_OR_EQUAL(8 * 4096, used);
    printf("storage: blank LittleFS uses %u of %u bytes\n", (unsigned)used, (unsigned)total);
}

TEST_CASE("storage: damaged partition is never formatted automatically", "[storage]")
{
    const esp_partition_t *part = audio_partition();
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_EQUAL(ESP_OK, storage_test_deinit());
    /* Not blank and not LittleFS: like a corrupted superblock */
    static const uint8_t garbage[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                        0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0x00};
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_erase_range(part, 0, 2 * 4096));
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_write(part, 0, garbage, sizeof(garbage)));

    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_FALSE(storage_sounds_available());
    uint8_t check[sizeof(garbage)];
    TEST_ASSERT_EQUAL(ESP_OK, esp_partition_read(part, 0, check, sizeof(check)));
    TEST_ASSERT_EQUAL_MEMORY(garbage, check, sizeof(garbage));

    /* Settings keep working, the library reports itself unavailable */
    storage_settings_t settings;
    TEST_ASSERT_EQUAL(ESP_OK, storage_settings_load(&settings));
    storage_upload_t *up = NULL;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, storage_upload_begin("tiket", NULL, NULL, 0, &up));
    TEST_ASSERT_NULL(up);
    size_t total = 1, used;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, storage_sound_list(NULL, 0, &total));
    TEST_ASSERT_EQUAL(0, total);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, storage_fs_info(&total, &used));
    char ids[2][STORAGE_ID_MAX + 1];
    TEST_ASSERT_EQUAL(0, storage_sound_ids(NULL, ids, 2));
    char path[STORAGE_PATH_MAX];
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, storage_sound_path("tiket", path, sizeof(path)));

    /* The explicit administrator action recovers the partition */
    TEST_ASSERT_EQUAL(ESP_OK, storage_format_sounds());
    TEST_ASSERT_TRUE(storage_sounds_available());
    TEST_ASSERT_EQUAL(ESP_OK, storage_sound_list(NULL, 0, &total));
    TEST_ASSERT_EQUAL(0, total);
}

TEST_CASE("storage: settings defaults, save writes only changed keys", "[storage]")
{
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    erase_nvs_namespace();

    storage_settings_t s;
    TEST_ASSERT_EQUAL(ESP_OK, storage_settings_load(&s));
    TEST_ASSERT_EQUAL(CONFIG_ALZAK_AUDIO_DEFAULT_VOLUME, s.volume_pct);
    TEST_ASSERT_FALSE(s.muted);
    TEST_ASSERT_FALSE(s.bt_keyboard_enabled);

    /* Unchanged values are not written at all */
    uint32_t writes = storage_test_nvs_writes();
    TEST_ASSERT_EQUAL(ESP_OK, storage_settings_save(&s));
    TEST_ASSERT_EQUAL_UINT32(writes, storage_test_nvs_writes());
    TEST_ASSERT_FALSE(nvs_key_exists("volume"));

    s.volume_pct = 40;
    TEST_ASSERT_EQUAL(ESP_OK, storage_settings_save(&s));
    TEST_ASSERT_EQUAL_UINT32(writes + 1, storage_test_nvs_writes());
    TEST_ASSERT_TRUE(nvs_key_exists("volume"));
    TEST_ASSERT_FALSE(nvs_key_exists("muted"));
    TEST_ASSERT_EQUAL(ESP_OK, storage_settings_save(&s));
    TEST_ASSERT_EQUAL_UINT32(writes + 1, storage_test_nvs_writes());

    s.muted = true;
    TEST_ASSERT_EQUAL(ESP_OK, storage_settings_save(&s));
    TEST_ASSERT_EQUAL_UINT32(writes + 2, storage_test_nvs_writes());
    s.bt_keyboard_enabled = true;
    s.volume_pct = 0;
    TEST_ASSERT_EQUAL(ESP_OK, storage_settings_save(&s));
    TEST_ASSERT_EQUAL_UINT32(writes + 4, storage_test_nvs_writes());

    /* The values survive a reboot */
    TEST_ASSERT_EQUAL(ESP_OK, storage_test_deinit());
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    storage_settings_t loaded;
    TEST_ASSERT_EQUAL(ESP_OK, storage_settings_load(&loaded));
    TEST_ASSERT_EQUAL(0, loaded.volume_pct);
    TEST_ASSERT_TRUE(loaded.muted);
    TEST_ASSERT_TRUE(loaded.bt_keyboard_enabled);

    s.volume_pct = 101;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_settings_save(&s));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_settings_save(NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_settings_load(NULL));

    erase_nvs_namespace(); /* leave the defaults for the other tests */
}

TEST_CASE("storage: wifi credentials set, get, clear and validation", "[storage]")
{
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_EQUAL(ESP_OK, storage_wifi_clear());
    storage_wifi_t got;
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_wifi_get(&got));

    storage_wifi_t creds = {.ssid = "Test SSID", .password = "test-passphrase"};
    TEST_ASSERT_EQUAL(ESP_OK, storage_wifi_set(&creds));
    TEST_ASSERT_EQUAL(ESP_OK, storage_wifi_get(&got));
    TEST_ASSERT_EQUAL_STRING("Test SSID", got.ssid);
    TEST_ASSERT_EQUAL_STRING("test-passphrase", got.password);

    storage_wifi_t open_net = {.ssid = "Open network", .password = ""};
    TEST_ASSERT_EQUAL(ESP_OK, storage_wifi_set(&open_net));
    TEST_ASSERT_EQUAL(ESP_OK, storage_wifi_get(&got));
    TEST_ASSERT_EQUAL_STRING("Open network", got.ssid);
    TEST_ASSERT_EQUAL_STRING("", got.password);

    storage_wifi_t bad = {.ssid = "", .password = "test-passphrase"};
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_wifi_set(&bad));
    strcpy(bad.ssid, "Test SSID");
    strcpy(bad.password, "1234567"); /* 7 characters */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_wifi_set(&bad));
    strcpy(bad.password, "x");
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_wifi_set(&bad));
    strcpy(bad.password, "tab\there!");
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_wifi_set(&bad));
    memset(bad.password, 'g', 64); /* 64 characters must be a hex PSK */
    bad.password[64] = '\0';
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_wifi_set(&bad));
    memset(bad.password, 'a', 64);
    TEST_ASSERT_EQUAL(ESP_OK, storage_wifi_set(&bad));
    memset(bad.password, 'p', 63);
    bad.password[63] = '\0';
    TEST_ASSERT_EQUAL(ESP_OK, storage_wifi_set(&bad));
    strcpy(bad.password, "12345678");
    TEST_ASSERT_EQUAL(ESP_OK, storage_wifi_set(&bad));
    memset(bad.ssid, 's', sizeof(bad.ssid)); /* not terminated */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_wifi_set(&bad));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_wifi_set(NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_wifi_get(NULL));

    /* The last valid credentials are stored */
    TEST_ASSERT_EQUAL(ESP_OK, storage_wifi_get(&got));
    TEST_ASSERT_EQUAL_STRING("Test SSID", got.ssid);
    TEST_ASSERT_EQUAL_STRING("12345678", got.password);

    TEST_ASSERT_EQUAL(ESP_OK, storage_wifi_clear());
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_wifi_get(&got));
    TEST_ASSERT_EQUAL_STRING("", got.ssid);
    TEST_ASSERT_EQUAL(ESP_OK, storage_wifi_clear());
}

static void assert_token(const char *s)
{
    TEST_ASSERT_EQUAL(32, strlen(s));
    for (size_t i = 0; i < 32; i++) {
        TEST_ASSERT_TRUE((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'));
    }
}

static void assert_softap_password(const char *s)
{
    TEST_ASSERT_EQUAL(12, strlen(s));
    for (size_t i = 0; i < 12; i++) {
        char c = s[i];
        TEST_ASSERT_TRUE((c >= '2' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'));
        TEST_ASSERT_NULL(strchr("0O1lIo", c));
    }
}

TEST_CASE("storage: secrets are created once, persist and regenerate", "[storage]")
{
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    erase_nvs_namespace();
    char player[STORAGE_SECRET_MAX + 1], admin[STORAGE_SECRET_MAX + 1], ap[STORAGE_SECRET_MAX + 1];
    char again[STORAGE_SECRET_MAX + 1];

    uint32_t writes = storage_test_nvs_writes();
    TEST_ASSERT_EQUAL(ESP_OK, storage_secret_get(STORAGE_SECRET_PLAYER_TOKEN, player, sizeof(player)));
    assert_token(player);
    TEST_ASSERT_EQUAL_UINT32(writes + 1, storage_test_nvs_writes());
    TEST_ASSERT_EQUAL(ESP_OK, storage_secret_get(STORAGE_SECRET_PLAYER_TOKEN, again, sizeof(again)));
    TEST_ASSERT_EQUAL_STRING(player, again);
    TEST_ASSERT_EQUAL_UINT32(writes + 1, storage_test_nvs_writes());

    TEST_ASSERT_EQUAL(ESP_OK, storage_secret_get(STORAGE_SECRET_ADMIN_TOKEN, admin, sizeof(admin)));
    assert_token(admin);
    TEST_ASSERT_NOT_EQUAL(0, strcmp(player, admin));
    TEST_ASSERT_EQUAL(ESP_OK, storage_secret_get(STORAGE_SECRET_SOFTAP_PASSWORD, ap, sizeof(ap)));
    assert_softap_password(ap);

    /* Exact buffer sizes work, smaller ones do not */
    TEST_ASSERT_EQUAL(ESP_OK, storage_secret_get(STORAGE_SECRET_ADMIN_TOKEN, again, 33));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, storage_secret_get(STORAGE_SECRET_ADMIN_TOKEN, again, 32));
    TEST_ASSERT_EQUAL(ESP_OK, storage_secret_get(STORAGE_SECRET_SOFTAP_PASSWORD, again, 13));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, storage_secret_get(STORAGE_SECRET_SOFTAP_PASSWORD, again, 12));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_secret_get((storage_secret_t)7, again, sizeof(again)));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_secret_get(STORAGE_SECRET_ADMIN_TOKEN, NULL, 33));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_secret_regenerate((storage_secret_t)7));

    /* Persist across a reboot */
    TEST_ASSERT_EQUAL(ESP_OK, storage_test_deinit());
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    TEST_ASSERT_EQUAL(ESP_OK, storage_secret_get(STORAGE_SECRET_PLAYER_TOKEN, again, sizeof(again)));
    TEST_ASSERT_EQUAL_STRING(player, again);
    TEST_ASSERT_EQUAL(ESP_OK, storage_secret_get(STORAGE_SECRET_SOFTAP_PASSWORD, again, sizeof(again)));
    TEST_ASSERT_EQUAL_STRING(ap, again);

    /* Regenerate replaces only the chosen secret */
    TEST_ASSERT_EQUAL(ESP_OK, storage_secret_regenerate(STORAGE_SECRET_PLAYER_TOKEN));
    TEST_ASSERT_EQUAL(ESP_OK, storage_secret_get(STORAGE_SECRET_PLAYER_TOKEN, again, sizeof(again)));
    assert_token(again);
    TEST_ASSERT_NOT_EQUAL(0, strcmp(player, again));
    TEST_ASSERT_EQUAL(ESP_OK, storage_secret_get(STORAGE_SECRET_ADMIN_TOKEN, again, sizeof(again)));
    TEST_ASSERT_EQUAL_STRING(admin, again);
    for (int i = 0; i < 10; i++) {
        TEST_ASSERT_EQUAL(ESP_OK, storage_secret_regenerate(STORAGE_SECRET_SOFTAP_PASSWORD));
        TEST_ASSERT_EQUAL(ESP_OK, storage_secret_get(STORAGE_SECRET_SOFTAP_PASSWORD, again, sizeof(again)));
        assert_softap_password(again);
    }

    /* A malformed stored value is replaced */
    nvs_handle_t h;
    TEST_ASSERT_EQUAL(ESP_OK, nvs_open("alzak", NVS_READWRITE, &h));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_str(h, "admin_token", "NOT-A-TOKEN"));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_commit(h));
    nvs_close(h);
    TEST_ASSERT_EQUAL(ESP_OK, storage_secret_get(STORAGE_SECRET_ADMIN_TOKEN, again, sizeof(again)));
    assert_token(again);
    erase_nvs_namespace();
}

TEST_CASE("storage: id, category and title validation", "[storage]")
{
    TEST_ASSERT_TRUE(storage_id_valid("tiket"));
    TEST_ASSERT_TRUE(storage_id_valid("zaloz_tiket"));
    TEST_ASSERT_TRUE(storage_id_valid("a-b_9"));
    TEST_ASSERT_TRUE(storage_id_valid("abcdefghijklmnopqrstuvwxyz0123456789_-abcdefghij")); /* 48 */
    TEST_ASSERT_FALSE(storage_id_valid("abcdefghijklmnopqrstuvwxyz0123456789_-abcdefghijk")); /* 49 */
    TEST_ASSERT_FALSE(storage_id_valid(""));
    TEST_ASSERT_FALSE(storage_id_valid(NULL));
    TEST_ASSERT_FALSE(storage_id_valid("../x"));
    TEST_ASSERT_FALSE(storage_id_valid("a/b"));
    TEST_ASSERT_FALSE(storage_id_valid("Tiket"));
    TEST_ASSERT_FALSE(storage_id_valid("tiket.mp3"));
    TEST_ASSERT_FALSE(storage_id_valid(" tiket"));
    TEST_ASSERT_FALSE(storage_id_valid("tiket\n"));
    TEST_ASSERT_FALSE(storage_id_valid("p\xc3\xa1tek")); /* "pátek" */

    TEST_ASSERT_TRUE(storage_category_valid("office"));
    TEST_ASSERT_TRUE(storage_category_valid("dev-2"));
    TEST_ASSERT_TRUE(storage_category_valid("abcdefghijklmnopqrstuvwxyz012345")); /* 32 */
    TEST_ASSERT_FALSE(storage_category_valid("abcdefghijklmnopqrstuvwxyz0123456")); /* 33 */
    TEST_ASSERT_FALSE(storage_category_valid("Office"));
    TEST_ASSERT_FALSE(storage_category_valid(""));
    TEST_ASSERT_FALSE(storage_category_valid(NULL));
    TEST_ASSERT_FALSE(storage_category_valid("../office"));

    TEST_ASSERT_TRUE(storage_title_valid("A m\xc3\xa1\xc5\xa1 na to tiket?"));       /* A máš na to tiket? */
    TEST_ASSERT_TRUE(storage_title_valid("M\xc4\x9b to lok\xc3\xa1ln\xc4\x9b funguje!")); /* Mě to lokálně */
    TEST_ASSERT_TRUE(storage_title_valid("Kdo zase rozbil produkci? \xf0\x9f\x98\x80"));  /* emoji */
    char title[STORAGE_TITLE_MAX + 2];
    memset(title, 'x', STORAGE_TITLE_MAX);
    title[STORAGE_TITLE_MAX] = '\0';
    TEST_ASSERT_TRUE(storage_title_valid(title));
    title[STORAGE_TITLE_MAX] = 'x';
    title[STORAGE_TITLE_MAX + 1] = '\0';
    TEST_ASSERT_FALSE(storage_title_valid(title));
    for (int i = 0; i < STORAGE_TITLE_MAX / 2; i++) { /* 32 x "á" = 64 bytes */
        title[2 * i] = (char)0xc3;
        title[2 * i + 1] = (char)0xa1;
    }
    title[STORAGE_TITLE_MAX] = '\0';
    TEST_ASSERT_TRUE(storage_title_valid(title));
    title[STORAGE_TITLE_MAX - 1] = '\0'; /* cut inside a character */
    TEST_ASSERT_FALSE(storage_title_valid(title));

    TEST_ASSERT_FALSE(storage_title_valid(""));
    TEST_ASSERT_FALSE(storage_title_valid(NULL));
    TEST_ASSERT_FALSE(storage_title_valid("two\nlines"));
    TEST_ASSERT_FALSE(storage_title_valid("tab\there"));
    TEST_ASSERT_FALSE(storage_title_valid("del\x7f"));
    TEST_ASSERT_FALSE(storage_title_valid("c1 \xc2\x85 control"));
    TEST_ASSERT_FALSE(storage_title_valid("bad \xc3"));
    TEST_ASSERT_FALSE(storage_title_valid("overlong \xc0\xaf"));
    TEST_ASSERT_FALSE(storage_title_valid("surrogate \xed\xa0\x80"));
    TEST_ASSERT_FALSE(storage_title_valid("too big \xf4\x90\x80\x80"));
    TEST_ASSERT_FALSE(storage_title_valid("stray \x80"));
}
