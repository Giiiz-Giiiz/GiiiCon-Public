# WAMR (third_party/wamr, unmodified subset of WAMR-2.4.5) as GiiiCon builds it (#9):
# fast interpreter, no AOT / JIT / WASI / libc, software bounds checks, instruction
# metering (the stop mechanism) and call-stack dumps for traps. Shared by the host build
# (root CMakeLists.txt) and the ESP-IDF component (components/wamr/CMakeLists.txt).
#
#   giii_wamr_sources(<out-var> <platform: linux | darwin | esp-idf> <target: X86_64 | AARCH64 | XTENSA>)
#   giii_wamr_configure(<target-lib> <platform> <target>)

get_filename_component(GIII_WAMR_DIR "${CMAKE_CURRENT_LIST_DIR}/../../third_party/wamr" ABSOLUTE)

function(giii_wamr_sources out platform target)
    set(w ${GIII_WAMR_DIR}/core)
    file(GLOB common ${w}/iwasm/common/*.c)
    file(GLOB interp ${w}/iwasm/interpreter/*.c)
    list(REMOVE_ITEM interp ${w}/iwasm/interpreter/wasm_interp_classic.c
                            ${w}/iwasm/interpreter/wasm_mini_loader.c)
    file(GLOB utils ${w}/shared/utils/*.c)
    file(GLOB ems ${w}/shared/mem-alloc/ems/*.c)
    if(platform STREQUAL "linux" OR platform STREQUAL "darwin")
        file(GLOB plat ${w}/shared/platform/${platform}/*.c ${w}/shared/platform/common/posix/*.c
                       ${w}/shared/platform/common/libc-util/*.c
                       ${w}/shared/platform/common/memory/*.c)
    else()
        file(GLOB plat ${w}/shared/platform/esp-idf/*.c ${w}/shared/platform/common/libc-util/*.c)
        # pthread_self() asserts on plain FreeRTOS tasks: GiiiCon's replacement instead
        list(REMOVE_ITEM plat ${w}/shared/platform/esp-idf/espidf_thread.c)
        list(APPEND plat ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/thread_shim_esp.c)
    endif()
    if(target STREQUAL "X86_64")
        set(arch ${w}/iwasm/common/arch/invokeNative_em64.s)
    elseif(target STREQUAL "AARCH64")
        set(arch ${w}/iwasm/common/arch/invokeNative_aarch64.s)
    else()
        set(arch ${w}/iwasm/common/arch/invokeNative_xtensa.s)
    endif()
    set(${out} ${common} ${interp} ${utils} ${ems} ${w}/shared/mem-alloc/mem_alloc.c ${plat} ${arch}
        PARENT_SCOPE)
endfunction()

function(giii_wamr_configure lib platform target)
    set(w ${GIII_WAMR_DIR}/core)
    target_include_directories(${lib} SYSTEM PUBLIC ${w}/iwasm/include)
    target_include_directories(${lib} PRIVATE ${w} ${w}/iwasm/common ${w}/iwasm/interpreter
        ${w}/shared/utils ${w}/shared/mem-alloc ${w}/shared/platform/include)
    if(platform STREQUAL "linux" OR platform STREQUAL "darwin")
        target_include_directories(${lib} PRIVATE ${w}/shared/platform/${platform}
                                                  ${w}/shared/platform/common/libc-util)
        if(platform STREQUAL "darwin")
            target_compile_definitions(${lib} PRIVATE BH_PLATFORM_DARWIN WASM_HAVE_MREMAP=0)
        else()
            target_compile_definitions(${lib} PRIVATE BH_PLATFORM_LINUX)
        endif()
    else()
        target_include_directories(${lib} PRIVATE ${w}/shared/platform/esp-idf
                                                  ${w}/shared/platform/common/libc-util)
        target_compile_definitions(${lib} PRIVATE BH_PLATFORM_ESP_IDF)
    endif()
    target_compile_definitions(${lib} PRIVATE
        BUILD_TARGET_${target}
        BH_MALLOC=wasm_runtime_malloc BH_FREE=wasm_runtime_free
        WASM_ENABLE_INTERP=1 WASM_ENABLE_FAST_INTERP=1 WASM_ENABLE_AOT=0 WASM_ENABLE_JIT=0
        WASM_ENABLE_FAST_JIT=0 WASM_ENABLE_LIBC_BUILTIN=0 WASM_ENABLE_LIBC_WASI=0
        WASM_ENABLE_MULTI_MODULE=0 WASM_ENABLE_THREAD_MGR=0 WASM_ENABLE_SHARED_MEMORY=0
        WASM_ENABLE_BULK_MEMORY=1 WASM_ENABLE_REF_TYPES=0 WASM_ENABLE_SIMD=0 WASM_ENABLE_GC=0
        WASM_ENABLE_MEMORY64=0 WASM_ENABLE_TAIL_CALL=0 WASM_ENABLE_EXCE_HANDLING=0
        WASM_ENABLE_INSTRUCTION_METERING=1 WASM_ENABLE_DUMP_CALL_STACK=1
        WASM_ENABLE_CUSTOM_NAME_SECTION=1 WASM_ENABLE_LOAD_CUSTOM_SECTION=0
        WASM_ENABLE_MEMORY_PROFILING=0 WASM_ENABLE_APP_FRAMEWORK=0 WASM_ENABLE_SPEC_TEST=0
        WASM_DISABLE_HW_BOUND_CHECK=1 WASM_DISABLE_STACK_HW_BOUND_CHECK=1
        WASM_DISABLE_WAKEUP_BLOCKING_OP=0 WASM_ENABLE_QUICK_AOT_ENTRY=0
        WASM_ENABLE_WAMR_COMPILER=0 WASM_ENABLE_LINUX_PERF=0
        WASM_MEM_ALLOC_WITH_USAGE=1) # linear memory and grow go through the budgeted allocator
endfunction()
