# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/runtime.c" "src/network.c"
        INCLUDE_DIRS "include"
        REQUIRES giii_net giii_bus giii_core giii_gfx giii_camera giii_sensor sdk wamr)
endif()
