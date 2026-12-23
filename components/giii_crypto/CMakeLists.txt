# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    set(mono "${CMAKE_CURRENT_LIST_DIR}/../../third_party/monocypher/src")
    idf_component_register(
        SRCS "src/sha256.c" "src/ed25519.c" "${mono}/monocypher.c"
             "${mono}/optional/monocypher-ed25519.c"
        INCLUDE_DIRS "include"
        PRIV_INCLUDE_DIRS "${mono}" "${mono}/optional")
endif()
