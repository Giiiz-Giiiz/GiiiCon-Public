# ESP-IDF component. Host builds compile the same sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/shell.c"
        INCLUDE_DIRS "include"
        PRIV_INCLUDE_DIRS "src"
        REQUIRES giii_gfx giii_input giii_core sdk)
endif()
