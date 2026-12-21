# Firmware update over the network with rollback (plan M3).
idf_component_register(
    SRCS "fw_update.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES app_update esp_app_format bootloader_support esp_partition log)
