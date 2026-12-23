# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(SRCS "src/buildinfo.c" INCLUDE_DIRS "include")

    include("${CMAKE_CURRENT_LIST_DIR}/cmake/giii_buildinfo.cmake")
    idf_build_get_property(idf_ver IDF_VER)
    giii_add_buildinfo(
        TARGET ${COMPONENT_LIB}
        OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated"
        PROFILE "${CONFIG_GIII_PROFILE_NAME}"
        BOARD "${CONFIG_GIII_BOARD_NAME}"
        IDF_VERSION "${idf_ver}")
endif()
