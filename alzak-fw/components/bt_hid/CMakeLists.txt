# Bluetooth controls (plan M2a): HID host for a numeric keypad and the listener for a BTHome
# button (Shelly BLU Button1), on NimBLE. Without CONFIG_ALZAK_BT_HID only stubs are compiled;
# bt and esp_hid then build nothing that reaches the image.
if(NOT CMAKE_BUILD_EARLY_EXPANSION AND CONFIG_BT_ENABLED AND NOT CONFIG_ALZAK_BT_HID)
    # Bluetooth is only used for these controls. A missing dependency of ALZAK_BT_HID (see its
    # Kconfig) would turn it off silently and leave a Bluetooth stack with nothing using it.
    message(FATAL_ERROR "Bluetooth is on but CONFIG_ALZAK_BT_HID is off: check sdkconfig.bt_hid "
                        "against the dependencies in components/bt_hid/Kconfig")
endif()
idf_component_register(
    SRCS "bt_hid.c" "bt_hid_keypad.c" "bt_hid_gap.c" "bt_hid_button.c"
    INCLUDE_DIRS "include"
    REQUIRES storage
    PRIV_REQUIRES bt esp_hid esp_event esp_timer log bthome)
