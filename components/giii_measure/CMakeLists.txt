# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/measure.c" "src/marker_esp.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_platform
        PRIV_REQUIRES giii_buildinfo esp_driver_gpio)
endif()
