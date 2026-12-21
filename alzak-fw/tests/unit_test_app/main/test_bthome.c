/*
 * BTHome v2 parser tests (plan M2a, Shelly BLU Button1). The encrypted vector is the worked
 * example of https://bthome.io/encryption/ (checked against Python's AES-CCM on 2026-12-19).
 */
#include <string.h>
#include "bthome.h"
#include "unity.h"

static const uint8_t EX_MAC[6] = {0x54, 0x48, 0xe6, 0x8f, 0x80, 0xa5};
static const uint8_t EX_KEY[16] = {0x23, 0x1d, 0x39, 0xc1, 0xd7, 0xcc, 0x1a, 0xb1,
                                   0xae, 0xe2, 0x24, 0xcd, 0x09, 0x6d, 0xb9, 0x32};
/* After the UUID: info 0x41 | ciphertext (6) | counter 33221100 | MIC 6c7c4519 */
static const uint8_t EX_DATA[] = {0x41, 0xe4, 0x45, 0xf3, 0xc9, 0x96, 0x2b, 0x33, 0x22,
                                  0x11, 0x00, 0x6c, 0x7c, 0x45, 0x19};

TEST_CASE("bthome: encrypted example from bthome.io decrypts", "[bthome]")
{
    bthome_packet_t p;
    TEST_ASSERT_EQUAL(ESP_OK, bthome_parse(EX_DATA, sizeof(EX_DATA), EX_MAC, EX_KEY, &p));
    TEST_ASSERT_TRUE(p.encrypted);
    TEST_ASSERT_FALSE(p.trigger_based);
    TEST_ASSERT_EQUAL_HEX32(0x00112233, p.counter);
    /* plaintext 02ca09 03bf13: temperature and humidity, no button */
    TEST_ASSERT_EQUAL(0, p.n_buttons);
    TEST_ASSERT_FALSE(p.has_packet_id);
}

TEST_CASE("bthome: wrong key, tampered data and missing key are rejected", "[bthome]")
{
    bthome_packet_t p;
    uint8_t key[16];
    memcpy(key, EX_KEY, sizeof(key));
    key[0] ^= 1;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_CRC, bthome_parse(EX_DATA, sizeof(EX_DATA), EX_MAC, key, &p));

    uint8_t data[sizeof(EX_DATA)];
    memcpy(data, EX_DATA, sizeof(data));
    data[2] ^= 0x80; /* ciphertext */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_CRC, bthome_parse(data, sizeof(data), EX_MAC, EX_KEY, &p));
    memcpy(data, EX_DATA, sizeof(data));
    data[7] ^= 1; /* counter is part of the nonce */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_CRC, bthome_parse(data, sizeof(data), EX_MAC, EX_KEY, &p));

    uint8_t mac[6];
    memcpy(mac, EX_MAC, sizeof(mac));
    mac[5] ^= 1; /* a packet copied from another device */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_CRC, bthome_parse(EX_DATA, sizeof(EX_DATA), mac, EX_KEY, &p));

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, bthome_parse(EX_DATA, sizeof(EX_DATA), EX_MAC, NULL, &p));
    TEST_ASSERT_TRUE(p.encrypted);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, bthome_parse(EX_DATA, 8, EX_MAC, EX_KEY, &p));
}

TEST_CASE("bthome: Shelly-style button advertisement is found and parsed", "[bthome]")
{
    /* flags | service data FCD2: info 0x44 (v2, trigger based), packet id 7, battery 100 %,
       button double press | complete local name "SBBT-002C" */
    static const uint8_t adv[] = {0x02, 0x01, 0x06,
                                  0x0a, 0x16, 0xd2, 0xfc, 0x44, 0x00, 0x07, 0x01, 0x64, 0x3a, 0x02,
                                  0x0a, 0x09, 'S', 'B', 'B', 'T', '-', '0', '0', '2', 'C'};
    size_t len = 0;
    const uint8_t *data = bthome_find(adv, sizeof(adv), &len);
    TEST_ASSERT_NOT_NULL(data);
    TEST_ASSERT_EQUAL(7, len);
    TEST_ASSERT_EQUAL_HEX8(0x44, data[0]);

    bthome_packet_t p;
    TEST_ASSERT_EQUAL(ESP_OK, bthome_parse(data, len, NULL, NULL, &p));
    TEST_ASSERT_FALSE(p.encrypted);
    TEST_ASSERT_TRUE(p.trigger_based);
    TEST_ASSERT_TRUE(p.has_packet_id);
    TEST_ASSERT_EQUAL(7, p.packet_id);
    TEST_ASSERT_TRUE(p.has_battery);
    TEST_ASSERT_EQUAL(100, p.battery_pct);
    TEST_ASSERT_EQUAL(1, p.n_buttons);
    TEST_ASSERT_EQUAL(BTHOME_BUTTON_DOUBLE_PRESS, p.button[0]);
}

TEST_CASE("bthome: objects of every length, several buttons, text and device info", "[bthome]")
{
    /* packet id, temperature (2), pressure (3), button none, button press, text "Hi",
       firmware version (4), device type (2) */
    static const uint8_t data[] = {0x40, 0x00, 0x09, 0x02, 0xca, 0x09, 0x04, 0x01, 0x02, 0x03,
                                   0x3a, 0x00, 0x3a, 0x01, 0x53, 0x02, 'H', 'i',
                                   0xf0, 0x01, 0x00, 0xf1, 0x01, 0x02, 0x03, 0x04};
    bthome_packet_t p;
    TEST_ASSERT_EQUAL(ESP_OK, bthome_parse(data, sizeof(data), NULL, NULL, &p));
    TEST_ASSERT_EQUAL(9, p.packet_id);
    TEST_ASSERT_EQUAL(2, p.n_buttons);
    TEST_ASSERT_EQUAL(BTHOME_BUTTON_NONE, p.button[0]);
    TEST_ASSERT_EQUAL(BTHOME_BUTTON_PRESS, p.button[1]);
}

TEST_CASE("bthome: malformed and unsupported data is rejected", "[bthome]")
{
    bthome_packet_t p;
    static const uint8_t v1[] = {0x20, 0x00, 0x01};
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, bthome_parse(v1, sizeof(v1), NULL, NULL, &p));
    static const uint8_t unknown_id[] = {0x40, 0x00, 0x01, 0x30, 0x01};
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, bthome_parse(unknown_id, sizeof(unknown_id), NULL, NULL, &p));
    static const uint8_t truncated[] = {0x40, 0x00, 0x01, 0x02, 0xca};
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, bthome_parse(truncated, sizeof(truncated), NULL, NULL, &p));
    static const uint8_t long_text[] = {0x40, 0x53, 0x05, 'a', 'b'};
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, bthome_parse(long_text, sizeof(long_text), NULL, NULL, &p));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, bthome_parse(NULL, 0, NULL, NULL, &p));

    size_t len = 0;
    static const uint8_t bad_len[] = {0x02, 0x01, 0x06, 0x09, 0x16, 0xd2, 0xfc, 0x44};
    TEST_ASSERT_NULL(bthome_find(bad_len, sizeof(bad_len), &len));
    static const uint8_t other_uuid[] = {0x05, 0x16, 0x0f, 0x18, 0x40, 0x00};
    TEST_ASSERT_NULL(bthome_find(other_uuid, sizeof(other_uuid), &len));
    static const uint8_t padded[] = {0x02, 0x01, 0x06, 0x00, 0x00, 0x00};
    TEST_ASSERT_NULL(bthome_find(padded, sizeof(padded), &len));
}
