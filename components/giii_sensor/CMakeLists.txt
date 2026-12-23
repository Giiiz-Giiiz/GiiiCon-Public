# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
include("${CMAKE_CURRENT_LIST_DIR}/bmi270_blob.cmake")
if(ESP_PLATFORM)
    set(blob_c "${CMAKE_CURRENT_BINARY_DIR}/bmi270_config.c")
    giii_bmi270_blob("${CMAKE_CURRENT_LIST_DIR}/../../third_party/bosch_bmi270/bmi270.c" "${blob_c}")
    idf_component_register(
        SRCS "src/chips.c" "src/sensor.c" "${blob_c}"
        INCLUDE_DIRS "include"
        REQUIRES giii_core giii_hal sdk)
endif()
