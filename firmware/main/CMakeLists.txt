idf_component_register(
    SRCS "secret_glue.c" "main.c" "usb_glue.c" "store_glue.c" "wasm_glue.c" "shell_glue.c" "lua_glue.c" "native_glue.c" "ota_glue.c" "ext_glue.c" "otg_glue.c" "bus_glue.c" "sd_glue.c"
    PRIV_REQUIRES giii_buildinfo giii_platform giii_measure giii_core giii_runtime_builtin sdk hello
                  giii_gfx giii_hal giii_input giii_audio giii_time giii_net giii_sensor giii_camera giii_usb giii_index giii_wasm giii_lua giii_native giii_ota app_update bootloader_support nvs_flash elf_loader giii_shell giii_theme giii_settings giii_ext giii_bus lwip esp_netif sdmmc esp_driver_sdspi giii_storage giii_trust giii_pkg giii_crypto giii_json esp_driver_gpio esp_driver_i2c esp_driver_uart heap esp_psram esp_timer esp_hw_support spi_flash freertos log fatfs wear_levelling)

# A golden test package (tests/fixtures/packages) for the boot suite's install check.
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../../tests/fixtures/packages/hello-signed.giii" BINARY)

# Trust anchor of the official index (#19): the TEST root unless the release config names the
# official one (CONFIG_GIII_INDEX_ROOT_FILE).
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../../${CONFIG_GIII_INDEX_ROOT_FILE}"
                       BINARY RENAME_TO giii_index_root)

# The boot suite's WASM module (#9), the same file the host tests run.
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../../tests/fixtures/wasm/selftest.wasm"
                       BINARY)

# A native app (#11) for the boot suite: real ESP32-S3 code, built by tests/fixtures/native.
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../../tests/fixtures/native/hello.elf"
                       BINARY)

# OS images made by the PC tool (#28, tests/fixtures/ota) for the boot suite's update checks.
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../../tests/fixtures/ota/good.gos"
                       BINARY)
target_add_binary_data(${COMPONENT_LIB} "${CMAKE_CURRENT_LIST_DIR}/../../tests/fixtures/ota/other-board.gos"
                       BINARY)
