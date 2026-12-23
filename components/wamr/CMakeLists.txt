# WAMR (third_party/wamr, unmodified WAMR-2.4.5 subset) for the WASM runtime (#9).
# Configuration shared with the host build: components/wamr/wamr.cmake.
if(ESP_PLATFORM)
    include("${CMAKE_CURRENT_LIST_DIR}/wamr.cmake")
    giii_wamr_sources(WAMR_SRCS esp-idf XTENSA)
    idf_component_register(SRCS ${WAMR_SRCS}
                           PRIV_REQUIRES pthread esp_timer esp_system freertos heap)
    giii_wamr_configure(${COMPONENT_LIB} esp-idf XTENSA)
    target_compile_options(${COMPONENT_LIB} PRIVATE -w) # third-party code: warnings are upstream's
endif()
