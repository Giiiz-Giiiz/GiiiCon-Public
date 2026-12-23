# Builds the vendored esp32-camera subset (third_party/esp32-camera, unmodified) for the GC0308.
# ESP-IDF only: the camera service (giii_camera) is host-testable without it.
if(ESP_PLATFORM)
    set(cam "${CMAKE_CURRENT_LIST_DIR}/../../third_party/esp32-camera")
    idf_component_register(
        SRCS "${cam}/driver/esp_camera.c" "${cam}/driver/cam_hal.c" "${cam}/driver/sensor.c"
             "${cam}/driver/sccb-ng.c" "${cam}/sensors/gc0308.c" "${cam}/target/esp32s3/ll_cam.c"
        INCLUDE_DIRS "${cam}/driver/include" "${cam}/conversions/include" "shim"
        PRIV_INCLUDE_DIRS "${cam}/driver/private_include" "${cam}/sensors/private_include"
                          "${cam}/target/private_include"
        REQUIRES driver
        PRIV_REQUIRES freertos nvs_flash esp_mm esp_timer esp_driver_i2c esp_driver_gpio)
    target_compile_options(${COMPONENT_LIB} PRIVATE -w) # third-party code: warnings are upstream's
endif()
