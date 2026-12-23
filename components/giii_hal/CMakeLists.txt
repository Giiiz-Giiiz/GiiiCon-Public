# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/i2c.c" "src/i2c_fake.c" "src/i2c_esp.c" "src/aw9523.c" "src/axp2101.c"
             "src/bm8563.c" "src/ft6336.c" "src/board_cores3.c" "src/sd.c" "src/spi_esp.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_core sdk
        PRIV_REQUIRES esp_driver_i2c esp_driver_spi esp_driver_gpio esp_rom)
endif()
