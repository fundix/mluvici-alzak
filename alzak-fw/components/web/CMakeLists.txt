# web_api.h (public, used by the unit tests) includes the player, storage, network, audio,
# fw_update and bt_hid headers.
# cJSON comes from the managed component espressif/cjson declared in idf_component.yml.
idf_component_register(
    SRCS "web.c" "web_api.c" "web_api_common.c" "web_api_sounds.c" "web_api_ota.c" "web_api_button.c"
         "web_json.c" "web_ui.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_http_server player storage network audio fw_update bt_hid
    PRIV_REQUIRES esp_app_format esp_timer espressif__cjson)

# The web UI (www/) is gzip-compressed at build time into a generated C table (web_ui.h).
# Only the Python of the ESP-IDF environment is needed; the output has no timestamps.
if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    idf_build_get_property(python PYTHON)
    set(ui_files
        "${COMPONENT_DIR}/www/index.html"
        "${COMPONENT_DIR}/www/app.css"
        "${COMPONENT_DIR}/www/app.js"
        "${COMPONENT_DIR}/www/admin.js"
        "${COMPONENT_DIR}/www/library.js")
    set(ui_table "${CMAKE_CURRENT_BINARY_DIR}/web_ui_assets.c")
    add_custom_command(
        OUTPUT "${ui_table}"
        COMMAND "${python}" "${COMPONENT_DIR}/tools/embed_assets.py" "${ui_table}" ${ui_files}
        DEPENDS "${COMPONENT_DIR}/tools/embed_assets.py" ${ui_files}
        COMMENT "Compressing the web UI"
        VERBATIM)
    target_sources(${COMPONENT_LIB} PRIVATE "${ui_table}")
endif()
