# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/camera.c" "src/image.c" "src/camera_esp.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_core sdk
        PRIV_REQUIRES esp32_camera freertos log)
endif()
