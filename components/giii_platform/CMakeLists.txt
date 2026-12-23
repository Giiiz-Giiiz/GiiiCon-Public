# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/platform_esp.c" "src/platform_fake.c"
        INCLUDE_DIRS "include"
        PRIV_REQUIRES esp_timer heap freertos)
endif()
