# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/theme.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_shell giii_audio giii_gfx giii_json giii_core sdk)
endif()
