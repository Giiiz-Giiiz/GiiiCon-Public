# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/settings.c" "src/os_settings.c" "src/settings_shell.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_shell giii_storage giii_json giii_core sdk)
endif()
