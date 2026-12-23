# Host (PC) build: unit tests and SDK examples against the fake platform backend.
# The device firmware is a separate ESP-IDF project in firmware/.
#
#   cmake -S . -B build/host -G Ninja && cmake --build build/host && ctest --test-dir build/host
cmake_minimum_required(VERSION 3.16)
project(giiicon_host C CXX ASM)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
add_compile_options(-Wall -Wextra -Werror -Wshadow "$<$<COMPILE_LANGUAGE:C>:-Wstrict-prototypes>")

option(GIII_SANITIZE "Build host targets with ASan/UBSan" ON)
if(GIII_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

include(components/giii_buildinfo/cmake/giii_buildinfo.cmake)

add_library(giii_platform_fake components/giii_platform/src/platform_fake.c)
target_include_directories(giii_platform_fake PUBLIC components/giii_platform/include)

add_library(giii_buildinfo components/giii_buildinfo/src/buildinfo.c)
target_include_directories(giii_buildinfo PUBLIC components/giii_buildinfo/include)
giii_add_buildinfo(TARGET giii_buildinfo OUT_DIR "${CMAKE_BINARY_DIR}/generated" PROFILE host
                   BOARD host-fake IDF_VERSION none)

add_library(giii_measure components/giii_measure/src/measure.c)
target_include_directories(giii_measure PUBLIC components/giii_measure/include)
target_link_libraries(giii_measure PUBLIC giii_platform_fake PRIVATE giii_buildinfo)

add_library(giii_core
    components/giii_core/src/handle.c components/giii_core/src/event.c
    components/giii_core/src/arbiter.c components/giii_core/src/service.c
    components/giii_core/src/request.c components/giii_core/src/log.c
    components/giii_core/src/supervisor.c)
target_include_directories(giii_core PUBLIC components/giii_core/include)
target_link_libraries(giii_core PUBLIC giii_sdk giii_platform_fake)

add_library(giii_runtime_builtin components/giii_runtime_builtin/src/builtin.c)
target_include_directories(giii_runtime_builtin PUBLIC components/giii_runtime_builtin/include)
target_link_libraries(giii_runtime_builtin PUBLIC giii_core)

add_library(giii_storage
    components/giii_storage/src/crc32.c components/giii_storage/src/fs_util.c
    components/giii_storage/src/fs_posix.c components/giii_storage/src/memfs.c
    components/giii_storage/src/path.c components/giii_storage/src/save.c
    components/giii_storage/src/kv.c components/giii_storage/src/backup.c
    components/giii_storage/src/service.c components/giii_storage/src/secret.c)
target_include_directories(giii_storage PUBLIC components/giii_storage/include)
target_link_libraries(giii_storage PUBLIC giii_core)

add_library(giii_trust components/giii_trust/src/trust.c)
target_include_directories(giii_trust PUBLIC components/giii_trust/include)
target_link_libraries(giii_trust PUBLIC giii_storage giii_core)

# Vendored, unmodified third-party code: compiled without our strict warning flags.
add_library(monocypher STATIC third_party/monocypher/src/monocypher.c
                              third_party/monocypher/src/optional/monocypher-ed25519.c)
target_include_directories(monocypher PUBLIC third_party/monocypher/src
                                             third_party/monocypher/src/optional)
target_compile_options(monocypher PRIVATE -w)

add_library(giii_crypto components/giii_crypto/src/sha256.c components/giii_crypto/src/ed25519.c)
target_include_directories(giii_crypto PUBLIC components/giii_crypto/include)
target_link_libraries(giii_crypto PRIVATE monocypher)
target_link_libraries(giii_storage PRIVATE monocypher)

add_library(giii_json components/giii_json/src/json.c)
target_include_directories(giii_json PUBLIC components/giii_json/include)
target_link_libraries(giii_json PUBLIC giii_sdk)

add_library(giii_pkg components/giii_pkg/src/container.c components/giii_pkg/src/manifest.c
                     components/giii_pkg/src/pkgmgr.c)
target_include_directories(giii_pkg PUBLIC components/giii_pkg/include)
target_link_libraries(giii_pkg PUBLIC giii_trust giii_storage giii_crypto giii_json giii_core)

add_library(giii_hal components/giii_hal/src/i2c.c components/giii_hal/src/i2c_fake.c
                     components/giii_hal/src/aw9523.c components/giii_hal/src/axp2101.c
                     components/giii_hal/src/bm8563.c components/giii_hal/src/ft6336.c
                     components/giii_hal/src/board_cores3.c components/giii_hal/src/sd.c)
target_include_directories(giii_hal PUBLIC components/giii_hal/include)
target_link_libraries(giii_hal PUBLIC giii_core)

include(components/giii_gfx/embed.cmake)
giii_embed_file("${CMAKE_SOURCE_DIR}/assets/fonts/giii-12.gft" giii_font_builtin
                "${CMAKE_BINARY_DIR}/generated/builtin_font.c")
giii_embed_file("${CMAKE_SOURCE_DIR}/examples/themes/large/fonts/giii-16.gft" giii_font_large
                "${CMAKE_BINARY_DIR}/generated/large_font.c")
add_library(giii_gfx components/giii_gfx/src/canvas.c components/giii_gfx/src/font.c
                     components/giii_gfx/src/image.c
                     components/giii_gfx/src/compositor.c components/giii_gfx/src/cmd.c
                     components/giii_gfx/src/display_fake.c
                     "${CMAKE_BINARY_DIR}/generated/builtin_font.c"
                     "${CMAKE_BINARY_DIR}/generated/large_font.c")
target_include_directories(giii_gfx PUBLIC components/giii_gfx/include)
target_link_libraries(giii_gfx PUBLIC giii_core)

add_library(giii_input components/giii_input/src/router.c components/giii_input/src/profile.c
                       components/giii_input/src/touch.c components/giii_input/src/gpio.c
                       components/giii_input/src/hid.c)
target_include_directories(giii_input PUBLIC components/giii_input/include)
target_link_libraries(giii_input PUBLIC giii_core giii_json)

add_library(giii_audio components/giii_audio/src/ring.c components/giii_audio/src/mixer.c
                       components/giii_audio/src/capture.c components/giii_audio/src/service.c
                       components/giii_audio/src/providers.c components/giii_audio/src/codecs.c)
target_include_directories(giii_audio PUBLIC components/giii_audio/include)
target_link_libraries(giii_audio PUBLIC giii_hal giii_core m)

add_library(giii_time components/giii_time/src/clock.c components/giii_time/src/tz.c
                      components/giii_time/src/jobs.c
                      components/giii_time/src/power.c components/giii_time/src/rtc.c)
target_include_directories(giii_time PUBLIC components/giii_time/include)
target_link_libraries(giii_time PUBLIC giii_hal giii_core)

add_library(giii_net components/giii_net/src/wifi.c components/giii_net/src/net.c
                     components/giii_net/src/ble.c components/giii_net/src/blemidi.c
                     components/giii_net/src/app.c components/giii_net/src/ble_adapters.c
                     components/giii_net/src/protocol.c components/giii_net/src/peer.c)
target_include_directories(giii_net PUBLIC components/giii_net/include)
target_link_libraries(giii_net PUBLIC giii_core giii_input)

include(components/giii_sensor/bmi270_blob.cmake)
giii_bmi270_blob("${CMAKE_SOURCE_DIR}/third_party/bosch_bmi270/bmi270.c"
                 "${CMAKE_BINARY_DIR}/generated/bmi270_config.c")
add_library(giii_sensor components/giii_sensor/src/chips.c components/giii_sensor/src/sensor.c
                        "${CMAKE_BINARY_DIR}/generated/bmi270_config.c")
target_include_directories(giii_sensor PUBLIC components/giii_sensor/include)
target_link_libraries(giii_sensor PUBLIC giii_hal giii_core m)

add_library(giii_camera components/giii_camera/src/camera.c components/giii_camera/src/image.c)
target_include_directories(giii_camera PUBLIC components/giii_camera/include)
target_link_libraries(giii_camera PUBLIC giii_core)

add_library(giii_usb components/giii_usb/src/proto.c components/giii_usb/src/server.c
                     components/giii_usb/src/msc.c components/giii_usb/src/import.c
                     components/giii_usb/src/otg.c)
target_include_directories(giii_usb PUBLIC components/giii_usb/include)
target_link_libraries(giii_usb PUBLIC giii_pkg giii_storage giii_json giii_crypto giii_core)

add_library(giii_index components/giii_index/src/index.c components/giii_index/src/fetch_fs.c)
target_include_directories(giii_index PUBLIC components/giii_index/include)
target_link_libraries(giii_index PUBLIC giii_pkg giii_storage giii_json giii_crypto giii_core)

# WAMR (#9): third-party code, built without our warnings and without sanitizers (its fast
# interpreter does deliberate unaligned accesses); our runtime adapter is checked as usual.
include(components/wamr/wamr.cmake)
if(APPLE)
    set(GIII_WAMR_PLATFORM darwin)
else()
    set(GIII_WAMR_PLATFORM linux)
endif()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64|ARM64)$")
    set(GIII_WAMR_TARGET AARCH64)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    set(GIII_WAMR_TARGET X86_64)
else()
    message(FATAL_ERROR "Unsupported WAMR host architecture: ${CMAKE_SYSTEM_PROCESSOR}")
endif()
giii_wamr_sources(WAMR_SRCS ${GIII_WAMR_PLATFORM} ${GIII_WAMR_TARGET})
add_library(wamr STATIC ${WAMR_SRCS})
giii_wamr_configure(wamr ${GIII_WAMR_PLATFORM} ${GIII_WAMR_TARGET})
# Upstream .s files contain preprocessor branches for Mach-O versus ELF symbols.
if(GIII_WAMR_TARGET STREQUAL "AARCH64")
    set_source_files_properties(third_party/wamr/core/iwasm/common/arch/invokeNative_aarch64.s
                               PROPERTIES LANGUAGE ASM COMPILE_OPTIONS "-x;assembler-with-cpp")
else()
    set_source_files_properties(third_party/wamr/core/iwasm/common/arch/invokeNative_em64.s
                               PROPERTIES LANGUAGE ASM COMPILE_OPTIONS "-x;assembler-with-cpp")
endif()
target_compile_options(wamr PRIVATE -w -fno-sanitize=all)
target_link_libraries(wamr PUBLIC pthread m)
if(APPLE)
    # The vendored native-call assembly includes its Darwin symbol variant.
    target_compile_definitions(wamr PRIVATE BH_PLATFORM_DARWIN WASM_DISABLE_WRITE_GS_BASE=1)
else()
    target_link_options(wamr PUBLIC "-Wl,-z,noexecstack") # invokeNative_em64.s has no GNU-stack note
endif()

add_library(giii_wasm components/giii_wasm/src/runtime.c components/giii_wasm/src/network.c)
target_include_directories(giii_wasm PUBLIC components/giii_wasm/include)
target_link_libraries(giii_wasm PUBLIC giii_bus wamr giii_gfx giii_camera giii_sensor giii_core giii_net)

include(components/lua/lua.cmake)
giii_lua_sources(LUA_SRCS)
add_library(lua STATIC ${LUA_SRCS})
giii_lua_configure(lua)
target_compile_options(lua PRIVATE -w)
target_link_libraries(lua PUBLIC m)

add_library(giii_native components/giii_native/src/elf.c components/giii_native/src/runtime.c)
target_include_directories(giii_native PUBLIC components/giii_native/include sdk/native/include)
target_link_libraries(giii_native PUBLIC giii_lua giii_crypto giii_gfx giii_core m)

add_library(giii_lua components/giii_lua/src/runtime.c components/giii_lua/src/network.c)
target_include_directories(giii_lua PUBLIC components/giii_lua/include)
target_link_libraries(giii_lua PUBLIC lua giii_bus giii_wasm giii_sensor giii_input giii_gfx giii_camera giii_storage giii_core giii_net)

add_library(giii_ota components/giii_ota/src/ota.c)
target_include_directories(giii_ota PUBLIC components/giii_ota/include)
target_link_libraries(giii_ota PUBLIC giii_crypto giii_core)

add_library(giii_bus components/giii_bus/src/bus.c components/giii_bus/src/hwprofile.c
                     components/giii_bus/src/devreg.c)
target_include_directories(giii_bus PUBLIC components/giii_bus/include)
target_link_libraries(giii_bus PUBLIC giii_input giii_json giii_core)

add_library(giii_ext components/giii_ext/src/ext.c components/giii_ext/src/widgets.c
                     components/giii_ext/src/ext_shell.c)
target_include_directories(giii_ext PUBLIC components/giii_ext/include)
target_link_libraries(giii_ext PUBLIC giii_shell giii_input giii_storage giii_json giii_core)

add_library(giii_settings components/giii_settings/src/settings.c
                          components/giii_settings/src/os_settings.c
                          components/giii_settings/src/settings_shell.c)
target_include_directories(giii_settings PUBLIC components/giii_settings/include)
target_link_libraries(giii_settings PUBLIC giii_shell giii_storage giii_json giii_core)

add_library(giii_theme components/giii_theme/src/theme.c)
target_include_directories(giii_theme PUBLIC components/giii_theme/include)
target_link_libraries(giii_theme PUBLIC giii_shell giii_audio giii_gfx giii_json giii_core m)

add_library(giii_shell components/giii_shell/src/shell.c)
target_include_directories(giii_shell PUBLIC components/giii_shell/include)
target_link_libraries(giii_shell PUBLIC giii_gfx giii_input giii_core)

add_library(giii_sdk sdk/src/sdk.c sdk/src/err.c)
target_include_directories(giii_sdk PUBLIC sdk/include)
target_link_libraries(giii_sdk PRIVATE giii_platform_fake)

# Minimal SDK app, runnable on the PC: ./build/host/hello
add_executable(hello examples/hello/main.c sdk/src/host_runner.c)
target_link_libraries(hello PRIVATE giii_sdk)

# Input sample (raw + logical APIs): ./build/host/input_demo tests/fixtures/input/gamepad-default.json
add_executable(input_demo examples/input_demo/main.c)
target_link_libraries(input_demo PRIVATE giii_input)

# Audio sample (synth + voice recorder): ./build/host/audio_demo synth.wav recording.wav
add_executable(audio_demo examples/audio_demo/main.c)
target_link_libraries(audio_demo PRIVATE giii_audio giii_platform_fake)

# Native ELF checker for app developers (#11): build/host/giii_native_check app.elf
add_executable(giii_native_check examples/native_check/main.c)
target_link_libraries(giii_native_check PRIVATE giii_native giii_lua giii_wasm giii_gfx giii_camera
                                                giii_core giii_crypto giii_sdk giii_platform_fake)
add_test(NAME native_check_fixtures
         COMMAND giii_native_check ${CMAKE_SOURCE_DIR}/tests/fixtures/native/hello.elf
                 ${CMAKE_SOURCE_DIR}/tests/fixtures/native/expert.elf)

# Hardware profile check for hardware.json authors (#26): build/host/giii_hw_check <dir>
add_executable(giii_hw_check examples/hw_check/main.c)
target_link_libraries(giii_hw_check PRIVATE giii_bus giii_input giii_json giii_core)
foreach(hw ports-input light-sensor)
    add_test(NAME hw_check_${hw} COMMAND giii_hw_check ${CMAKE_SOURCE_DIR}/examples/hardware/${hw})
endforeach()

# Theme check and preview for theme authors (#23): build/host/giii_theme_check <dir> [--preview out]
add_executable(giii_theme_check examples/theme_check/main.c)
target_link_libraries(giii_theme_check PRIVATE giii_theme giii_shell giii_input giii_audio giii_hal
                                               giii_gfx giii_json giii_core giii_platform_fake
                                               giii_sdk m)
foreach(th retro minimal large)
    add_test(NAME theme_check_${th}
             COMMAND giii_theme_check ${CMAKE_SOURCE_DIR}/examples/themes/${th}
                     --preview ${CMAKE_BINARY_DIR}/theme-preview/${th})
    set_tests_properties(theme_check_${th} PROPERTIES PASS_REGULAR_EXPRESSION "ok: schema 1")
endforeach()

# The OS settings registry for the PC tools (#24): build/host/giii_settings_dump
add_executable(giii_settings_dump examples/settings_dump/main.c)
target_link_libraries(giii_settings_dump PRIVATE giii_settings giii_shell giii_input giii_gfx giii_storage
                                                 giii_json giii_core giii_platform_fake giii_sdk)

# USB companion simulator (#20): build/host/giii_usb_sim, used by `giii usb --sim`
add_executable(giii_usb_sim examples/usb_sim/main.c examples/usb_sim/os_sim.c)
target_link_libraries(giii_usb_sim PRIVATE giii_settings giii_ota giii_lua giii_usb giii_pkg giii_trust giii_storage giii_json
                                           giii_crypto monocypher giii_core giii_sdk
                                           giii_platform_fake)

enable_testing()
foreach(t test_measure test_platform_fake test_sdk test_core_handle test_core_event
          test_core_arbiter test_core_request test_core_service test_supervisor
          test_runtime_builtin test_storage_path test_storage_save test_storage_kv
          test_storage_backup test_storage_secret test_storage_service test_trust test_crypto test_json test_pkg_container
          test_pkg_manifest test_pkgmgr test_hal test_sd test_gfx test_input test_audio test_time test_net test_net_protocol test_net_bindings test_sensor test_camera test_usb test_index test_wasm test_lua test_native test_shell test_ota test_theme test_settings test_ext test_usb_otg test_bus)
    add_executable(${t} tests/host/${t}.c)
    target_include_directories(${t} PRIVATE tests/host)
    target_compile_definitions(${t} PRIVATE GIII_FIXTURES="${CMAKE_SOURCE_DIR}/tests/fixtures")
    target_link_libraries(${t} PRIVATE giii_bus giii_ext giii_settings giii_theme giii_ota giii_shell giii_native giii_lua giii_wasm giii_index giii_usb giii_camera giii_sensor giii_net giii_time giii_audio giii_input giii_gfx giii_hal giii_pkg giii_json monocypher giii_crypto giii_trust giii_storage giii_runtime_builtin giii_core giii_measure giii_sdk giii_platform_fake
                                       giii_buildinfo)
    add_test(NAME ${t} COMMAND ${t})
endforeach()
target_compile_definitions(test_shell PRIVATE GIII_SHOTS="${CMAKE_BINARY_DIR}/shell-shots")
target_compile_definitions(test_ext PRIVATE GIII_EXAMPLES="${CMAKE_SOURCE_DIR}/examples")
target_compile_definitions(test_settings PRIVATE GIII_EXAMPLES="${CMAKE_SOURCE_DIR}/examples")
target_compile_definitions(test_theme PRIVATE GIII_SHOTS="${CMAKE_BINARY_DIR}/shell-shots"
                                              GIII_EXAMPLES="${CMAKE_SOURCE_DIR}/examples")
target_compile_definitions(test_lua PRIVATE GIII_EXAMPLES="${CMAKE_SOURCE_DIR}/examples/lua")
add_test(NAME example_hello COMMAND hello dev.giiicon.examples.hello)
set_tests_properties(example_hello PROPERTIES PASS_REGULAR_EXPRESSION "hello from dev.giiicon.examples.hello")

add_test(NAME example_input_demo COMMAND input_demo
         ${CMAKE_SOURCE_DIR}/tests/fixtures/input/gamepad-default.json)
set_tests_properties(example_input_demo PROPERTIES PASS_REGULAR_EXPRESSION
                     "poll after unplug: jump=0.*reserved HOME")

add_test(NAME example_audio_demo COMMAND audio_demo ${CMAKE_BINARY_DIR}/synth.wav
                                                   ${CMAKE_BINARY_DIR}/recording.wav)
set_tests_properties(example_audio_demo PROPERTIES PASS_REGULAR_EXPRESSION
                     "refused: microphone permission.*indicator ON.*stopped, mic idle.*played back 16000")

# The Python companion (CLI / GUI client) against the simulator: same protocol, two implementations.
# Prefer the locked tools environment for companion tests when uv has created it.
if(NOT DEFINED Python3_EXECUTABLE)
    if(EXISTS "${CMAKE_SOURCE_DIR}/tools/.venv/bin/python")
        set(Python3_EXECUTABLE "${CMAKE_SOURCE_DIR}/tools/.venv/bin/python")
    elseif(EXISTS "${CMAKE_SOURCE_DIR}/tools/.venv/Scripts/python.exe")
        set(Python3_EXECUTABLE "${CMAKE_SOURCE_DIR}/tools/.venv/Scripts/python.exe")
    endif()
endif()
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
    add_test(NAME usb_companion_e2e
             COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/tools/usb_companion_e2e.py
                     $<TARGET_FILE:giii_usb_sim> ${CMAKE_SOURCE_DIR}/tests/fixtures/packages)
    set_tests_properties(usb_companion_e2e PROPERTIES
                         ENVIRONMENT "PYTHONPATH=${CMAKE_SOURCE_DIR}/tools/src")
endif()

# C++ consumers must be able to include the public SDK header.
add_executable(test_sdk_cxx tests/host/test_sdk_cxx.cpp)
target_link_libraries(test_sdk_cxx PRIVATE giii_sdk giii_platform_fake)
add_test(NAME test_sdk_cxx COMMAND test_sdk_cxx)

# Same isolated Lua/WASM artifacts, deterministic fake PC backends (#27).
add_executable(giii_sim sdk/src/simulator.c)
target_link_libraries(giii_sim PRIVATE giii_lua giii_wasm giii_storage giii_sdk giii_platform_fake)

option(GIII_BUILD_FUZZ "Build libFuzzer targets in the same host tree" OFF)
if(GIII_BUILD_FUZZ)
    add_subdirectory(tests/fuzz fuzz)
endif()
