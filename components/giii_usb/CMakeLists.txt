# ESP-IDF component. Host builds compile the portable sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/proto.c" "src/server.c" "src/msc.c" "src/import.c" "src/otg.c" "src/usb_esp.c" "src/usb_host_esp.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_core giii_pkg giii_storage sdk wear_levelling
        PRIV_REQUIRES giii_json giii_crypto tinyusb usb esp_driver_usb_serial_jtag freertos log
                      esp_timer)
endif()
