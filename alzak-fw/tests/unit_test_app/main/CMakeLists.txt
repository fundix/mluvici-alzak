# Each component owner adds its own test_<component>.c and fixtures/<component>_*.* files:
# they are picked up here, so this list never needs editing. A fixture fixtures/foo_bar.mp3
# is embedded as _binary_foo_bar_mp3_start / _binary_foo_bar_mp3_end.
# New files need a reconfigure; scripts/qemu_unit_tests.sh always runs one.
file(GLOB test_srcs "${CMAKE_CURRENT_LIST_DIR}/test_*.c")
file(GLOB_RECURSE fixtures "${CMAKE_CURRENT_LIST_DIR}/fixtures/*")

idf_component_register(
    SRCS ${test_srcs}
    INCLUDE_DIRS "."
    WHOLE_ARCHIVE  # keep TEST_CASE registrations nothing references
    PRIV_REQUIRES unity audio player storage network web bthome fw_update app_update bootloader_support
                  esp_app_format
                  esp_timer nvs_flash esp_partition esp_http_server esp_netif
                  joltwallet__littlefs espressif__cjson
    EMBED_FILES "../../../main/assets/test_phrase.mp3"
                "../../../main/assets/test_phrase.wav"
                ${fixtures})
