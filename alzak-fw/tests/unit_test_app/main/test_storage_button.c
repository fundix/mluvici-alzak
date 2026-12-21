/*
 * Storage tests for the Bluetooth button records (plan M2a): bound button with its key, and the
 * actions of the four kinds of press.
 */
#include <string.h>
#include "nvs.h"
#include "storage.h"
#include "unity.h"

static void erase_button_keys(void)
{
    nvs_handle_t h;
    TEST_ASSERT_EQUAL(ESP_OK, nvs_open("alzak", NVS_READWRITE, &h));
    nvs_erase_key(h, "ble_btn");
    nvs_erase_key(h, "btn_map");
    TEST_ASSERT_EQUAL(ESP_OK, nvs_commit(h));
    nvs_close(h);
}

TEST_CASE("storage: bluetooth button set, get with and without key, clear", "[storage]")
{
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    erase_button_keys();
    storage_ble_button_t got;
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_ble_button_get(&got));

    storage_ble_button_t b = {.mac = {0x7c, 0xc6, 0xb6, 0x01, 0x02, 0x03}};
    TEST_ASSERT_EQUAL(ESP_OK, storage_ble_button_set(&b));
    TEST_ASSERT_EQUAL(ESP_OK, storage_ble_button_get(&got));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(b.mac, got.mac, 6);
    TEST_ASSERT_FALSE(got.has_key);

    b.has_key = true;
    for (int i = 0; i < STORAGE_BTN_KEY_LEN; i++) {
        b.key[i] = (uint8_t)(0xa0 + i);
    }
    TEST_ASSERT_EQUAL(ESP_OK, storage_ble_button_set(&b));
    TEST_ASSERT_EQUAL(ESP_OK, storage_ble_button_get(&got));
    TEST_ASSERT_TRUE(got.has_key);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(b.key, got.key, STORAGE_BTN_KEY_LEN);

    TEST_ASSERT_EQUAL(ESP_OK, storage_ble_button_clear());
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_ble_button_get(&got));
    TEST_ASSERT_EQUAL(ESP_OK, storage_ble_button_clear()); /* nothing to clear */
}

TEST_CASE("storage: button actions saved, validated, damaged record ignored", "[storage]")
{
    TEST_ASSERT_EQUAL(ESP_OK, storage_init());
    erase_button_keys();
    storage_btn_binding_t map[STORAGE_BTN_EVENTS];
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_btn_map_get(map));

    storage_btn_binding_t want[STORAGE_BTN_EVENTS] = {
        [STORAGE_BTN_PRESS] = {.action = STORAGE_BTN_ACTION_RANDOM, .arg = ""},
        [STORAGE_BTN_DOUBLE] = {.action = STORAGE_BTN_ACTION_PLAY, .arg = "take_094108"},
        [STORAGE_BTN_TRIPLE] = {.action = STORAGE_BTN_ACTION_RANDOM, .arg = "office"},
        [STORAGE_BTN_LONG] = {.action = STORAGE_BTN_ACTION_NONE, .arg = ""},
    };
    TEST_ASSERT_EQUAL(ESP_OK, storage_btn_map_set(want));
    TEST_ASSERT_EQUAL(ESP_OK, storage_btn_map_get(map));
    for (int i = 0; i < STORAGE_BTN_EVENTS; i++) {
        TEST_ASSERT_EQUAL(want[i].action, map[i].action);
        TEST_ASSERT_EQUAL_STRING(want[i].arg, map[i].arg);
    }

    storage_btn_binding_t bad[STORAGE_BTN_EVENTS];
    memcpy(bad, want, sizeof(bad));
    strcpy(bad[STORAGE_BTN_DOUBLE].arg, "../status");
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_btn_map_set(bad));
    memcpy(bad, want, sizeof(bad));
    bad[STORAGE_BTN_DOUBLE].arg[0] = '\0'; /* play needs an id */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_btn_map_set(bad));
    memcpy(bad, want, sizeof(bad));
    bad[STORAGE_BTN_LONG].action = 9;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, storage_btn_map_set(bad));
    TEST_ASSERT_EQUAL(ESP_OK, storage_btn_map_get(map)); /* the saved mapping stays */
    TEST_ASSERT_EQUAL_STRING("take_094108", map[STORAGE_BTN_DOUBLE].arg);

    /* A record of another size (older or newer firmware) reads as "no mapping". */
    nvs_handle_t h;
    TEST_ASSERT_EQUAL(ESP_OK, nvs_open("alzak", NVS_READWRITE, &h));
    const uint8_t other[3] = {1, 2, 3};
    TEST_ASSERT_EQUAL(ESP_OK, nvs_set_blob(h, "btn_map", other, sizeof(other)));
    TEST_ASSERT_EQUAL(ESP_OK, nvs_commit(h));
    nvs_close(h);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, storage_btn_map_get(map));
    erase_button_keys();
}
