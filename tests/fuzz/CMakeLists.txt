# libFuzzer targets (clang only):
#   cmake -S . -B build/host -G Ninja -DGIII_BUILD_FUZZ=ON
#   cmake --build build/host --target fuzz_package
#   build/host/fuzz/fuzz_package -max_total_time=60 tests/fuzz/corpus/package
cmake_minimum_required(VERSION 3.16)
project(giiicon_fuzz C)
set(ROOT ${CMAKE_CURRENT_LIST_DIR}/../..)
set(CMAKE_C_STANDARD 11)
add_compile_options(-g -O1 -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined)
add_link_options(-fsanitize=fuzzer,address,undefined)

set(LIB_SRCS
    ${ROOT}/components/giii_json/src/json.c
    ${ROOT}/components/giii_pkg/src/container.c
    ${ROOT}/components/giii_pkg/src/manifest.c
    ${ROOT}/components/giii_crypto/src/sha256.c
    ${ROOT}/components/giii_crypto/src/ed25519.c
    ${ROOT}/components/giii_storage/src/memfs.c
    ${ROOT}/components/giii_storage/src/fs_util.c
    ${ROOT}/components/giii_storage/src/path.c
    ${ROOT}/components/giii_storage/src/crc32.c
    ${ROOT}/components/giii_input/src/router.c
    ${ROOT}/components/giii_input/src/profile.c
    ${ROOT}/components/giii_input/src/hid.c
    ${ROOT}/components/giii_audio/src/ring.c
    ${ROOT}/components/giii_audio/src/mixer.c
    ${ROOT}/components/giii_audio/src/capture.c
    ${ROOT}/components/giii_audio/src/providers.c
    ${ROOT}/components/giii_time/src/clock.c
    ${ROOT}/components/giii_time/src/tz.c
    ${ROOT}/components/giii_time/src/jobs.c
    ${ROOT}/components/giii_net/src/blemidi.c
    ${ROOT}/components/giii_net/src/net.c
    ${ROOT}/components/giii_net/src/wifi.c
    ${ROOT}/components/giii_net/src/protocol.c
    ${ROOT}/components/giii_net/src/ble.c
    ${ROOT}/components/giii_net/src/app.c
    ${ROOT}/components/giii_net/src/peer.c
    ${ROOT}/components/giii_usb/src/proto.c
    ${ROOT}/components/giii_index/src/index.c
    ${ROOT}/components/giii_index/src/fetch_fs.c
    ${ROOT}/components/giii_usb/src/server.c
    ${ROOT}/components/giii_usb/src/msc.c
    ${ROOT}/components/giii_usb/src/import.c
    ${ROOT}/components/giii_pkg/src/pkgmgr.c
    ${ROOT}/components/giii_storage/src/save.c
    ${ROOT}/components/giii_storage/src/backup.c
    ${ROOT}/components/giii_trust/src/trust.c
    ${ROOT}/components/giii_ota/src/ota.c
    ${ROOT}/components/giii_core/src/arbiter.c
    ${ROOT}/components/giii_core/src/event.c
    ${ROOT}/components/giii_core/src/handle.c
    ${ROOT}/components/giii_core/src/log.c
    ${ROOT}/components/giii_core/src/request.c
    ${ROOT}/components/giii_core/src/service.c
    ${ROOT}/components/giii_core/src/supervisor.c
    ${ROOT}/sdk/src/err.c
    ${ROOT}/third_party/monocypher/src/monocypher.c
    ${ROOT}/third_party/monocypher/src/optional/monocypher-ed25519.c)
set(LIB_INCS ${ROOT}/sdk/include ${ROOT}/components/giii_json/include
    ${ROOT}/components/giii_pkg/include ${ROOT}/components/giii_crypto/include
    ${ROOT}/components/giii_storage/include ${ROOT}/components/giii_core/include
    ${ROOT}/components/giii_platform/include ${ROOT}/components/giii_trust/include
    ${ROOT}/components/giii_input/include ${ROOT}/components/giii_audio/include
    ${ROOT}/components/giii_time/include ${ROOT}/components/giii_net/include
    ${ROOT}/components/giii_hal/include ${ROOT}/components/giii_usb/include
    ${ROOT}/components/giii_index/include ${ROOT}/components/giii_ota/include
    ${ROOT}/third_party/monocypher/src ${ROOT}/third_party/monocypher/src/optional)

# The Lua runtime (#10) with the same Lua build as the device (components/lua/lua.cmake).
include(${ROOT}/components/lua/lua.cmake)
giii_lua_sources(LUA_SRCS)
add_library(fuzz_lua_vm STATIC ${LUA_SRCS})
giii_lua_configure(fuzz_lua_vm)
target_compile_options(fuzz_lua_vm PRIVATE -w)

foreach(t fuzz_json fuzz_manifest fuzz_package fuzz_hid fuzz_input_profile fuzz_wav fuzz_jobs fuzz_tz fuzz_ble fuzz_usbproto fuzz_index fuzz_ota)
    add_executable(${t} ${t}.c ${LIB_SRCS})
    target_include_directories(${t} PRIVATE ${LIB_INCS})
    target_link_libraries(${t} PRIVATE m)
endforeach()
target_compile_definitions(fuzz_index PRIVATE GIII_FIXTURES="${ROOT}/tests/fixtures")

add_executable(fuzz_lua fuzz_lua.c ${LIB_SRCS} ${ROOT}/components/giii_lua/src/runtime.c
               ${ROOT}/components/giii_lua/src/network.c
               ${ROOT}/components/giii_gfx/src/cmd.c ${ROOT}/components/giii_gfx/src/canvas.c
               ${ROOT}/components/giii_gfx/src/font.c
               ${ROOT}/components/giii_platform/src/platform_fake.c
               ${ROOT}/components/giii_bus/src/bus.c ${ROOT}/components/giii_bus/src/devreg.c)
target_include_directories(fuzz_lua PRIVATE ${LIB_INCS} ${ROOT}/components/giii_lua/include
                           ${ROOT}/components/giii_wasm/include ${ROOT}/third_party/wamr/core/iwasm/include
                           ${ROOT}/components/giii_gfx/include ${ROOT}/components/giii_camera/include
                           ${ROOT}/components/giii_sensor/include ${ROOT}/components/giii_bus/include)
target_link_libraries(fuzz_lua PRIVATE fuzz_lua_vm m)

# The native ELF checker (#11) with the device's symbol table.
add_executable(fuzz_native_elf fuzz_native_elf.c ${LIB_SRCS}
               ${ROOT}/components/giii_native/src/elf.c ${ROOT}/components/giii_native/src/runtime.c
               ${ROOT}/components/giii_gfx/src/cmd.c ${ROOT}/components/giii_gfx/src/canvas.c
               ${ROOT}/components/giii_gfx/src/font.c)
target_include_directories(fuzz_native_elf PRIVATE ${LIB_INCS} ${ROOT}/components/giii_native/include
                           ${ROOT}/sdk/native/include ${ROOT}/components/giii_lua/include
                           ${ROOT}/third_party/lua
                           ${ROOT}/components/giii_wasm/include ${ROOT}/third_party/wamr/core/iwasm/include
                           ${ROOT}/components/giii_gfx/include ${ROOT}/components/giii_camera/include
                           ${ROOT}/components/giii_sensor/include)
target_link_libraries(fuzz_native_elf PRIVATE m)

# Themes (#23): theme.json and the BMP decoder. The shell (for the default style) builds on
# its own: its private strings.h must not shadow the C library's for the other sources.
add_library(fuzz_shell STATIC ${ROOT}/components/giii_shell/src/shell.c
            ${ROOT}/components/giii_gfx/src/font.c ${ROOT}/components/giii_gfx/src/canvas.c)
target_include_directories(fuzz_shell PRIVATE ${LIB_INCS} ${ROOT}/components/giii_gfx/include
                           ${ROOT}/components/giii_shell/include ${ROOT}/components/giii_shell/src)
add_executable(fuzz_theme fuzz_theme.c ${LIB_SRCS} ${ROOT}/components/giii_theme/src/theme.c
               ${ROOT}/components/giii_gfx/src/image.c)
target_include_directories(fuzz_theme PRIVATE ${LIB_INCS} ${ROOT}/components/giii_theme/include
                           ${ROOT}/components/giii_gfx/include ${ROOT}/components/giii_shell/include)
target_link_libraries(fuzz_theme PRIVATE fuzz_shell m)

# Settings profiles (#24).
add_executable(fuzz_profile fuzz_profile.c ${LIB_SRCS} ${ROOT}/components/giii_settings/src/settings.c
               ${ROOT}/components/giii_settings/src/os_settings.c)
target_include_directories(fuzz_profile PRIVATE ${LIB_INCS} ${ROOT}/components/giii_settings/include)
target_link_libraries(fuzz_profile PRIVATE m)

# Extension points (#25).
add_executable(fuzz_ext fuzz_ext.c ${LIB_SRCS} ${ROOT}/components/giii_ext/src/ext.c)
target_include_directories(fuzz_ext PRIVATE ${LIB_INCS} ${ROOT}/components/giii_ext/include)
target_link_libraries(fuzz_ext PRIVATE m)

# USB OTG (#21): configuration descriptors and USB-MIDI packets.
add_executable(fuzz_usbdesc fuzz_usbdesc.c ${LIB_SRCS} ${ROOT}/components/giii_usb/src/otg.c)
target_include_directories(fuzz_usbdesc PRIVATE ${LIB_INCS} ${ROOT}/components/giii_usb/include)
target_link_libraries(fuzz_usbdesc PRIVATE m)

# External hardware (#26): hardware.json.
add_executable(fuzz_hwprofile fuzz_hwprofile.c ${LIB_SRCS} ${ROOT}/components/giii_bus/src/bus.c
               ${ROOT}/components/giii_bus/src/hwprofile.c)
target_include_directories(fuzz_hwprofile PRIVATE ${LIB_INCS} ${ROOT}/components/giii_bus/include)
target_link_libraries(fuzz_hwprofile PRIVATE m)

# Authenticated encrypted OS records (#7), including valid outer save CRC.
add_executable(fuzz_secret fuzz_secret.c ${LIB_SRCS} ${ROOT}/components/giii_storage/src/secret.c)
target_include_directories(fuzz_secret PRIVATE ${LIB_INCS})
target_link_libraries(fuzz_secret PRIVATE m)
