# ESP-IDF component. Host builds compile the portable sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/index.c" "src/fetch_fs.c" "src/fetch_http_esp.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_core giii_pkg giii_storage sdk
        PRIV_REQUIRES giii_json giii_crypto esp_http_client mbedtls log)
endif()
