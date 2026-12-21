/*
 * POST /ota and the firmware part of GET /status against the fake backend (plan M3). The real
 * update path (flash, hash check) is tested in test_fw_update.c.
 */
#include <string.h>
#include "test_web_fake.h"
#include "unity.h"

#define OTA_URI "/api/v1/ota"
#define OCTET   "application/octet-stream"

static void accept_updates(void)
{
    tw_reset();
    tw.fw.updates_accepted = true;
}

static int post(size_t len, size_t chunk, long fail_after)
{
    return tw_send(WEB_METHOD_POST, OTA_URI, TW_AUTH_ADMIN, OCTET, len, (int64_t)len, chunk, fail_after);
}

static const char *detail(void)
{
    const cJSON *d = cJSON_GetObjectItem(tw_json, "detail");
    return cJSON_IsString(d) ? d->valuestring : "";
}

static void assert_running_firmware_kept(void)
{
    TEST_ASSERT_EQUAL(0, tw.restart_calls);
    TEST_ASSERT_FALSE(tw.maintenance); /* the player works again */
    TEST_ASSERT_EQUAL(tw.maintenance_on, tw.maintenance_off);
}

TEST_CASE("web ota: a build without signing refuses updates", "[web]")
{
    tw_reset();
    EXPECT(501, "not_implemented", post(4096, 0, -1));
    TEST_ASSERT_TRUE(tw_resp.close_connection); /* the body is not read */
    TEST_ASSERT_EQUAL(0, tw.ota_begin_calls + tw.maintenance_on + tw_recv_calls());
}

TEST_CASE("web ota: a signed image is streamed, then the device restarts", "[web]")
{
    accept_updates();
    TEST_ASSERT_EQUAL(200, post(5000, 700, -1));
    TEST_ASSERT_EQUAL_STRING("restarting", cJSON_GetObjectItem(tw_json, "state")->valuestring);
    TEST_ASSERT_EQUAL_STRING("test-2.0", cJSON_GetObjectItem(tw_json, "version")->valuestring);
    TEST_ASSERT_EQUAL(5000, tw.ota_expected);
    TEST_ASSERT_EQUAL(5000, tw.ota_written);
    TEST_ASSERT_TRUE(tw.data_ok);
    TEST_ASSERT_EQUAL(1, tw.ota_finish_calls);
    TEST_ASSERT_EQUAL(0, tw.ota_abort_calls);
    TEST_ASSERT_EQUAL(1, tw.restart_calls);
    TEST_ASSERT_TRUE(tw.maintenance); /* stays on until the restart */
    TEST_ASSERT_EQUAL(0, tw.maintenance_off);
}

TEST_CASE("web ota: role, content type and length are checked first", "[web]")
{
    accept_updates();
    EXPECT(403, "forbidden", tw_send(WEB_METHOD_POST, OTA_URI, TW_AUTH_PLAYER, OCTET, 100, 100, 0, -1));
    EXPECT(415, "unsupported_format", tw_send(WEB_METHOD_POST, OTA_URI, TW_AUTH_ADMIN, "audio/mpeg", 100, 100, 0, -1));
    TEST_ASSERT_TRUE(tw_resp.close_connection);
    EXPECT(415, "unsupported_format", tw_send(WEB_METHOD_POST, OTA_URI, TW_AUTH_ADMIN, NULL, 100, 100, 0, -1));
    EXPECT(411, "length_required", tw_send(WEB_METHOD_POST, OTA_URI, TW_AUTH_ADMIN, OCTET, 100, -1, 0, -1));
    EXPECT(400, "empty_body", tw_send(WEB_METHOD_POST, OTA_URI, TW_AUTH_ADMIN, OCTET, 0, 0, 0, -1));
    TEST_ASSERT_EQUAL(0, tw.ota_begin_calls + tw.maintenance_on + tw.restart_calls);
    TEST_ASSERT_EQUAL(200, tw_send(WEB_METHOD_POST, OTA_URI, TW_AUTH_ADMIN, "Application/Octet-Stream; x=1", 300,
                                   300, 0, -1));
}

TEST_CASE("web ota: begin errors leave the player running", "[web]")
{
    static const struct {
        esp_err_t err;
        int status;
        const char *code;
    } cases[] = {
        {ESP_ERR_INVALID_SIZE, 413, "body_too_large"},
        {ESP_ERR_INVALID_STATE, 409, "busy"},
        {ESP_ERR_NOT_SUPPORTED, 501, "not_implemented"},
        {ESP_FAIL, 500, "internal_error"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        accept_updates();
        tw.ota_begin_err = cases[i].err;
        EXPECT(cases[i].status, cases[i].code, post(4096, 0, -1));
        TEST_ASSERT_TRUE(tw_resp.close_connection);
        TEST_ASSERT_EQUAL(1, tw.maintenance_on);
        TEST_ASSERT_EQUAL(0, tw.ota_write_calls + tw.ota_finish_calls + tw.ota_abort_calls);
        assert_running_firmware_kept();
    }
}

TEST_CASE("web ota: a wrong image is aborted and the running firmware stays", "[web]")
{
    accept_updates();
    tw.ota_write_fail_at = 1;
    tw.ota_write_err = ESP_ERR_NOT_SUPPORTED; /* header check in fw_update */
    EXPECT(415, "unsupported_format", post(8192, 0, -1));
    TEST_ASSERT_EQUAL_STRING("image of another project than Alzak", detail());
    TEST_ASSERT_TRUE(tw_resp.close_connection);
    TEST_ASSERT_EQUAL(1, tw.ota_abort_calls);
    TEST_ASSERT_EQUAL(0, tw.ota_finish_calls);
    assert_running_firmware_kept();

    accept_updates();
    tw.ota_write_fail_at = 3;
    tw.ota_write_err = ESP_FAIL; /* flash write */
    EXPECT(500, "storage_error", post(8192, 0, -1));
    TEST_ASSERT_EQUAL(1, tw.ota_abort_calls);
    assert_running_firmware_kept();

    accept_updates();
    tw.ota_write_fail_at = 2;
    tw.ota_write_err = ESP_ERR_INVALID_SIZE;
    EXPECT(400, "invalid_image", post(8192, 0, -1));
    assert_running_firmware_kept();
}

TEST_CASE("web ota: interrupted upload and failed verification", "[web]")
{
    accept_updates();
    EXPECT(400, "body_incomplete", post(8192, 1000, 3000));
    TEST_ASSERT_TRUE(tw_resp.close_connection);
    TEST_ASSERT_EQUAL(1, tw.ota_abort_calls);
    TEST_ASSERT_EQUAL(0, tw.ota_finish_calls);
    assert_running_firmware_kept();

    accept_updates();
    tw.ota_finish_err = ESP_ERR_INVALID_CRC; /* wrong signature or damaged image */
    EXPECT(400, "invalid_image", post(4096, 0, -1));
    TEST_ASSERT_EQUAL(1, tw.ota_finish_calls);
    TEST_ASSERT_EQUAL(0, tw.ota_abort_calls); /* finish frees the update itself */
    assert_running_firmware_kept();
}

TEST_CASE("web ota: status shows the firmware slot and a rollback", "[web]")
{
    tw_reset();
    tw.fw.updates_accepted = true;
    tw.fw.pending_verify = true;
    strcpy(tw.fw.running, "ota_1");
    strcpy(tw.fw.rolled_back, "ota_0");
    TEST_ASSERT_EQUAL(200, tw_call(WEB_METHOD_GET, "/api/v1/status", TW_AUTH_PLAYER, NULL));
    const cJSON *fw = cJSON_GetObjectItem(tw_json, "firmware");
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(fw, "updates")));
    TEST_ASSERT_EQUAL_STRING("ota_1", cJSON_GetObjectItem(fw, "partition")->valuestring);
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(fw, "pending_verify")));
    TEST_ASSERT_EQUAL_STRING("ota_0", cJSON_GetObjectItem(fw, "rolled_back")->valuestring);
}
