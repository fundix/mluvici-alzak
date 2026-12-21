idf_component_register(
    SRCS "storage.c" "storage_nvs.c" "storage_validate.c" "storage_catalog.c" "storage_query.c"
         "storage_upload.c" "storage_button.c" "storage_rename.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES nvs_flash esp_partition esp_hw_support joltwallet__littlefs)
