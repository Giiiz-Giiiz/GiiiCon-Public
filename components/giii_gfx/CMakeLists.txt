# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
include("${CMAKE_CURRENT_LIST_DIR}/embed.cmake")
if(ESP_PLATFORM)
    set(font_c "${CMAKE_CURRENT_BINARY_DIR}/builtin_font.c")
    giii_embed_file("${CMAKE_CURRENT_LIST_DIR}/../../assets/fonts/giii-12.gft" giii_font_builtin
                    "${font_c}")
    set(large_font_c "${CMAKE_CURRENT_BINARY_DIR}/large_font.c")
    giii_embed_file("${CMAKE_CURRENT_LIST_DIR}/../../examples/themes/large/fonts/giii-16.gft"
                    giii_font_large "${large_font_c}")
    idf_component_register(
        SRCS "src/canvas.c" "src/font.c" "src/image.c" "src/compositor.c" "src/cmd.c" "src/ili9342_esp.c"
             "${font_c}" "${large_font_c}"
        INCLUDE_DIRS "include"
        REQUIRES giii_core giii_hal sdk
        PRIV_REQUIRES esp_driver_spi esp_driver_gpio heap esp_rom freertos)
endif()
