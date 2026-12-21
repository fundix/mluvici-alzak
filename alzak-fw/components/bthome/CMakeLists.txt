# BTHome v2 parser and decryption (plan M2a, Shelly BLU Button1). No Bluetooth dependency:
# unit-tested in QEMU.
idf_component_register(
    SRCS "bthome.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES mbedtls)
