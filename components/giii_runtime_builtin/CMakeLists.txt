# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(SRCS "src/builtin.c" INCLUDE_DIRS "include" REQUIRES giii_core sdk)
endif()
