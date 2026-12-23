# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/wifi.c" "src/net.c" "src/ble.c" "src/blemidi.c" "src/wifi_esp.c"
             "src/sock_esp.c" "src/tls_esp.c" "src/protocol.c" "src/peer.c" "src/app.c"
             "src/ble_adapters.c" "src/ble_esp.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_core giii_input sdk
        PRIV_REQUIRES esp_wifi esp_netif esp_event lwip freertos esp-tls mbedtls esp_timer bt nvs_flash)
endif()
