# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/ring.c" "src/mixer.c" "src/capture.c" "src/service.c" "src/providers.c"
             "src/codecs.c" "src/i2s_esp.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_core giii_hal sdk
        PRIV_REQUIRES esp_driver_i2s esp_timer freertos heap)
endif()
