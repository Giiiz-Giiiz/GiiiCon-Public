# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/container.c" "src/manifest.c" "src/pkgmgr.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_core giii_storage giii_crypto giii_trust giii_json sdk)
endif()
