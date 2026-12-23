# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/router.c" "src/profile.c" "src/touch.c" "src/gpio.c" "src/hid.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_core giii_json sdk)
endif()
