# Lua 5.4.7 (third_party/lua, unmodified) as GiiiCon builds it (#10): the core, the auxiliary
# library and the base / coroutine / math / string / table / utf8 libraries. lstrlib.c is
# replaced by lstrlib_budget.c (a step limit for pattern matching, marked lines only). No io,
# os, package, debug or linit.c: apps never get them. Shared by the host build (root
# CMakeLists.txt) and the ESP-IDF component (components/lua/CMakeLists.txt).
#
#   giii_lua_sources(<out-var>)
#   giii_lua_configure(<target-lib>)

get_filename_component(GIII_LUA_DIR "${CMAKE_CURRENT_LIST_DIR}/../../third_party/lua" ABSOLUTE)

function(giii_lua_sources out)
    set(l ${GIII_LUA_DIR})
    set(core lapi lcode lctype ldebug ldo ldump lfunc lgc llex lmem lobject lopcodes lparser
             lstate lstring ltable ltm lundump lvm lzio)
    set(libs lauxlib lbaselib lcorolib lmathlib ltablib lutf8lib)
    set(srcs)
    foreach(f IN LISTS core libs)
        list(APPEND srcs ${l}/${f}.c)
    endforeach()
    list(APPEND srcs ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/lstrlib_budget.c)
    set(${out} ${srcs} PARENT_SCOPE)
endfunction()

function(giii_lua_configure lib)
    target_include_directories(${lib} PUBLIC ${GIII_LUA_DIR})
    # Nested C levels (pcall, metamethods, coroutines, require, parser nesting) cost about
    # 500 B of stack each on the ESP32-S3 (measured in QEMU, boot suite lua.cstack). Lua's
    # default of 200 would need 100 KB; 40 fits the 32 KB Lua stack (firmware/main/lua_glue.c)
    # with room for -Og frames.
    target_compile_definitions(${lib} PUBLIC LUAI_MAXCCALLS=40)
endfunction()
