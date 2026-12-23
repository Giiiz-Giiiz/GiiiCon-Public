# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/bus.c" "src/hwprofile.c" "src/devreg.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_input giii_json giii_core sdk)
endif()
