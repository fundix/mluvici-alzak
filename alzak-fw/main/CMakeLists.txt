idf_component_register(
    SRCS "main.c" "m0_console.c" "admin_cmds.c" "bt_cmds.c" "ble_actions.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES audio board player storage network web bt_hid fw_update
                  console esp_app_format esp_timer esp_system esp_wifi
    EMBED_FILES "assets/test_phrase.mp3" "assets/test_phrase.wav")
