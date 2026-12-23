# giii_embed_file(<file> <symbol> <out.c>): writes a C source defining
#   const uint8_t <symbol>_data[]; const size_t <symbol>_len;
# Used for the built-in font so host tests and the firmware share one mechanism.
function(giii_embed_file file symbol out)
    file(READ "${file}" hex HEX)
    string(LENGTH "${hex}" n)
    math(EXPR bytes "${n} / 2")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," body "${hex}")
    string(REGEX REPLACE "((0x..,){24})" "\\1\n    " body "${body}")
    file(WRITE "${out}.tmp"
        "/* Generated from ${file}. Do not edit. */\n#include <stddef.h>\n#include <stdint.h>\n"
        "const uint8_t ${symbol}_data[${bytes}] = {\n    ${body}\n};\n"
        "const size_t ${symbol}_len = ${bytes};\n")
    file(COPY_FILE "${out}.tmp" "${out}" ONLY_IF_DIFFERENT)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${file}")
endfunction()
