# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/handle.c" "src/event.c" "src/arbiter.c" "src/service.c" "src/request.c"
             "src/log.c" "src/supervisor.c"
        INCLUDE_DIRS "include"
        REQUIRES sdk giii_platform)
endif()
