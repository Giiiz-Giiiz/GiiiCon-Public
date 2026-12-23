# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/ext.c" "src/widgets.c" "src/ext_shell.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_shell giii_input giii_storage giii_json giii_core sdk)
endif()
