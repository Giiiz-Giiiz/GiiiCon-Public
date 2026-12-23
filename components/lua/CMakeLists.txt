# Lua (third_party/lua, unmodified 5.4.7 subset) for the Lua runtime (#10).
# Configuration shared with the host build: components/lua/lua.cmake.
if(ESP_PLATFORM)
    include("${CMAKE_CURRENT_LIST_DIR}/lua.cmake")
    giii_lua_sources(LUA_SRCS)
    idf_component_register(SRCS ${LUA_SRCS})
    giii_lua_configure(${COMPONENT_LIB})
    target_compile_options(${COMPONENT_LIB} PRIVATE -w) # third-party code: warnings are upstream's
endif()
