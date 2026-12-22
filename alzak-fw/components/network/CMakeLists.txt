# network.c and network_http.c talk to Wi-Fi and the HTTP server; network_sm.c and
# network_form.c are pure logic covered by tests/unit_test_app (no Wi-Fi in QEMU).
idf_component_register(
    SRCS "network.c" "network_http.c" "network_mdns.c" "network_sm.c" "network_form.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_http_server
    PRIV_REQUIRES esp_wifi esp_netif esp_event esp_timer lwip storage espressif__mdns)
