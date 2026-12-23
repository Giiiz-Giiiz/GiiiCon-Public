# giii_bmi270_blob(<bmi270.c> <out.c>): extracts Bosch's bmi270_config_file[] (8192 bytes)
# from the vendored, unmodified driver source into
#   const uint8_t giii_bmi270_config[8192];
# at configure time. The rest of the Bosch driver is not compiled.
function(giii_bmi270_blob src out)
    file(READ "${src}" text)
    string(REGEX MATCH "const uint8_t bmi270_config_file\\[\\][ \t\r\n]*=[ \t\r\n]*{([^}]*)}" m "${text}")
    if(NOT m)
        message(FATAL_ERROR "bmi270_config_file[] not found in ${src}")
    endif()
    set(body "${CMAKE_MATCH_1}")
    string(REGEX MATCHALL "0x[0-9a-fA-F][0-9a-fA-F]" bytes "${body}")
    list(LENGTH bytes n)
    if(NOT n EQUAL 8192)
        message(FATAL_ERROR "bmi270_config_file[] has ${n} bytes, expected 8192")
    endif()
    get_filename_component(name "${src}" NAME)
    file(WRITE "${out}.tmp"
        "/* Generated from third_party/bosch_bmi270/${name} (Bosch Sensortec, BSD-3-Clause). Do not edit. */\n"
        "#include <stdint.h>\n"
        "const uint8_t giii_bmi270_config[8192] = {${body}};\n")
    file(COPY_FILE "${out}.tmp" "${out}" ONLY_IF_DIFFERENT)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${src}")
endfunction()
