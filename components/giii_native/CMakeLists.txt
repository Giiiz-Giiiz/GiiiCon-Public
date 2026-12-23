# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/elf.c" "src/runtime.c"
        INCLUDE_DIRS "include" "../../sdk/native/include"
        REQUIRES giii_core giii_gfx giii_lua giii_crypto sdk)
endif()
