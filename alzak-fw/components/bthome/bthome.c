/*
 * BTHome v2 parser. Object lengths from https://bthome.io/format/; encryption from
 * https://bthome.io/encryption/: nonce = MAC | UUID (D2 FC) | device info | counter,
 * payload = info | ciphertext | counter (4) | MIC (4), AES-128-CCM with a 4-byte tag.
 */
#include "bthome.h"

#include <string.h>
#include "psa/crypto.h"

#define AD_TYPE_SERVICE_DATA_16 0x16
#define INFO_ENCRYPTED 0x01
#define INFO_TRIGGER_BASED 0x04
#define INFO_VERSION_SHIFT 5
#define BTHOME_VERSION 2
#define COUNTER_LEN 4
#define MIC_LEN 4
#define NONCE_LEN 13
#define MAX_OBJECTS_LEN 32 /* a legacy advertisement holds at most 31 bytes */

#define OBJ_PACKET_ID 0x00
#define OBJ_BATTERY 0x01
#define OBJ_BUTTON 0x3A
#define OBJ_COMMAND 0x3B
#define OBJ_TEXT 0x53
#define OBJ_RAW 0x54
#define LEN_VARIABLE 0xFF

/* Data length after the object id; 0 = unknown id, LEN_VARIABLE = length in the next byte. */
static uint8_t object_len(uint8_t id)
{
    if (id >= 0x15 && id <= 0x2D) {
        return 1; /* binary sensors */
    }
    switch (id) {
    case 0x00: case 0x01: case 0x09: case 0x0F: case 0x10: case 0x11: case 0x2E: case 0x2F:
    case 0x3A: case 0x46: case 0x57: case 0x58: case 0x59: case 0x60: case 0x64: case 0x65:
    case 0x67:
        return 1;
    case 0x02: case 0x03: case 0x06: case 0x07: case 0x08: case 0x0C: case 0x0D: case 0x0E:
    case 0x12: case 0x13: case 0x14: case 0x3C: case 0x3D: case 0x3F: case 0x40: case 0x41:
    case 0x43: case 0x44: case 0x45: case 0x47: case 0x48: case 0x49: case 0x4A: case 0x51:
    case 0x52: case 0x56: case 0x5A: case 0x5D: case 0x5E: case 0x5F: case 0x61: case 0x66:
    case 0xF0:
        return 2;
    case 0x04: case 0x05: case 0x0A: case 0x0B: case 0x42: case 0x4B: case 0xF2:
        return 3;
    case 0x3E: case 0x4C: case 0x4D: case 0x4E: case 0x4F: case 0x50: case 0x55: case 0x5B:
    case 0x5C: case 0x62: case 0x63: case 0xF1:
        return 4;
    case OBJ_COMMAND: case OBJ_TEXT: case OBJ_RAW:
        return LEN_VARIABLE;
    default:
        return 0;
    }
}

const uint8_t *bthome_find(const uint8_t *adv, size_t adv_len, size_t *len)
{
    if (adv == NULL || len == NULL) {
        return NULL;
    }
    size_t i = 0;
    while (i < adv_len) {
        const uint8_t field_len = adv[i];
        if (field_len == 0) {
            break; /* padding: end of the significant part */
        }
        if (i + 1 + field_len > adv_len) {
            return NULL;
        }
        const uint8_t *field = &adv[i + 1]; /* AD type, then data */
        if (field[0] == AD_TYPE_SERVICE_DATA_16 && field_len >= 4 &&
            (uint16_t)(field[1] | (field[2] << 8)) == BTHOME_UUID) {
            *len = (size_t)field_len - 3;
            return &field[3];
        }
        i += 1 + (size_t)field_len;
    }
    return NULL;
}

static esp_err_t ccm_decrypt(const uint8_t *key, const uint8_t nonce[NONCE_LEN], const uint8_t *in, size_t in_len,
                             uint8_t *out, size_t out_size, size_t *out_len)
{
    if (psa_crypto_init() != PSA_SUCCESS) {
        return ESP_FAIL;
    }
    const psa_algorithm_t alg = PSA_ALG_AEAD_WITH_SHORTENED_TAG(PSA_ALG_CCM, MIC_LEN);
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attr, BTHOME_KEY_LEN * 8);
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_DECRYPT);
    psa_set_key_algorithm(&attr, alg);
    psa_key_id_t key_id = PSA_KEY_ID_NULL;
    if (psa_import_key(&attr, key, BTHOME_KEY_LEN, &key_id) != PSA_SUCCESS) {
        return ESP_FAIL;
    }
    const psa_status_t st =
        psa_aead_decrypt(key_id, alg, nonce, NONCE_LEN, NULL, 0, in, in_len, out, out_size, out_len);
    psa_destroy_key(key_id);
    if (st == PSA_ERROR_INVALID_SIGNATURE) {
        return ESP_ERR_INVALID_CRC;
    }
    return st == PSA_SUCCESS ? ESP_OK : ESP_FAIL;
}

static esp_err_t parse_objects(const uint8_t *p, size_t len, bthome_packet_t *out)
{
    size_t i = 0;
    while (i < len) {
        const uint8_t id = p[i++];
        uint8_t n = object_len(id);
        if (n == 0) {
            return ESP_ERR_NOT_SUPPORTED;
        }
        if (n == LEN_VARIABLE) {
            if (i >= len) {
                return ESP_ERR_INVALID_SIZE;
            }
            /* text/raw: length byte + data; command: (length & 0x1f) + length byte + opcode */
            n = id == OBJ_COMMAND ? (uint8_t)((p[i] & 0x1f) + 2) : (uint8_t)(p[i] + 1);
        }
        if (i + n > len) {
            return ESP_ERR_INVALID_SIZE;
        }
        if (id == OBJ_PACKET_ID) {
            out->has_packet_id = true;
            out->packet_id = p[i];
        } else if (id == OBJ_BATTERY) {
            out->has_battery = true;
            out->battery_pct = p[i];
        } else if (id == OBJ_BUTTON && out->n_buttons < BTHOME_MAX_BUTTONS) {
            out->button[out->n_buttons++] = p[i];
        }
        i += n;
    }
    return ESP_OK;
}

esp_err_t bthome_parse(const uint8_t *data, size_t len, const uint8_t mac[6], const uint8_t *key,
                       bthome_packet_t *out)
{
    if (out == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    if (data == NULL || len < 1) {
        return ESP_ERR_INVALID_SIZE;
    }
    const uint8_t info = data[0];
    if ((info >> INFO_VERSION_SHIFT) != BTHOME_VERSION) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    out->encrypted = (info & INFO_ENCRYPTED) != 0;
    out->trigger_based = (info & INFO_TRIGGER_BASED) != 0;
    if (!out->encrypted) {
        return parse_objects(&data[1], len - 1, out);
    }

    if (len < 1 + COUNTER_LEN + MIC_LEN) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (key == NULL || mac == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    const size_t ct_len = len - 1 - COUNTER_LEN - MIC_LEN;
    if (ct_len > MAX_OBJECTS_LEN) {
        return ESP_ERR_INVALID_SIZE;
    }
    const uint8_t *counter = &data[1 + ct_len];
    uint8_t nonce[NONCE_LEN];
    memcpy(nonce, mac, 6);
    nonce[6] = (uint8_t)(BTHOME_UUID & 0xff);
    nonce[7] = (uint8_t)(BTHOME_UUID >> 8);
    nonce[8] = info;
    memcpy(&nonce[9], counter, COUNTER_LEN);

    /* PSA expects ciphertext followed by the tag; on the air the counter sits between them. */
    uint8_t in[MAX_OBJECTS_LEN + MIC_LEN];
    memcpy(in, &data[1], ct_len);
    memcpy(&in[ct_len], &counter[COUNTER_LEN], MIC_LEN);
    uint8_t plain[MAX_OBJECTS_LEN];
    size_t plain_len = 0;
    esp_err_t err = ccm_decrypt(key, nonce, in, ct_len + MIC_LEN, plain, sizeof(plain), &plain_len);
    if (err != ESP_OK) {
        return err;
    }
    out->counter = (uint32_t)counter[0] | ((uint32_t)counter[1] << 8) | ((uint32_t)counter[2] << 16) |
                   ((uint32_t)counter[3] << 24);
    err = parse_objects(plain, plain_len, out);
    memset(plain, 0, sizeof(plain));
    return err;
}
