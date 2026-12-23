# ESP-IDF component. Host builds compile these sources from the root CMakeLists.txt.
if(ESP_PLATFORM)
    idf_component_register(
        SRCS "src/crc32.c" "src/fs_util.c" "src/fs_posix.c" "src/path.c" "src/save.c"
             "src/kv.c" "src/backup.c" "src/service.c" "src/secret.c"
        INCLUDE_DIRS "include"
        PRIV_INCLUDE_DIRS "../../third_party/monocypher/src"
        REQUIRES giii_core sdk giii_crypto
        PRIV_REQUIRES fatfs vfs)
endif()
