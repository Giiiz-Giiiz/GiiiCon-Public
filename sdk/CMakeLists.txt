# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/sdk.c" "src/err.c"
        INCLUDE_DIRS "include"
        PRIV_REQUIRES giii_platform)
endif()
