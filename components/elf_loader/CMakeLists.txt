# Espressif elf_loader (third_party/elf_loader, unmodified 1.3.3 subset) for native ELF
# apps (#11). Replaces upstream's CMakeLists (which needs espressif/cmake_utilities).
if(ESP_PLATFORM)
    set(e "${CMAKE_CURRENT_LIST_DIR}/../../third_party/elf_loader")
    idf_component_register(
        SRCS "${e}/src/esp_elf_symbol.c" "${e}/src/esp_elf.c" "${e}/src/esp_elf_adapter.c"
             "${e}/src/arch/esp_elf_xtensa.c"
        INCLUDE_DIRS "${e}/include"
        PRIV_REQUIRES spi_flash esp_mm
        LDFRAGMENTS "${e}/linker.lf")
    # upstream defines these through cmake_utilities (cu_pkg_define_version)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE ELF_LOADER_VER_MAJOR=1
                               ELF_LOADER_VER_MINOR=3 ELF_LOADER_VER_PATCH=3)
    target_compile_options(${COMPONENT_LIB} PRIVATE -w) # third-party code: warnings are upstream's
endif()
