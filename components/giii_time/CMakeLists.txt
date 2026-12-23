# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/clock.c" "src/tz.c" "src/jobs.c" "src/power.c" "src/rtc.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_core giii_hal giii_platform sdk)
endif()
