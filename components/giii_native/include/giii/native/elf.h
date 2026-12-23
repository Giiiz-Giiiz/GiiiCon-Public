/*
 * Native ELF inspection (#11): everything the loader (Espressif elf_loader) will touch
 * is checked here first, on the bytes alone, before any of the app's code runs.
 *
 * The loader trusts its input: it follows section offsets, string and symbol indices
 * and writes every relocation through the target address without bounds checks. So an
 * ELF reaches it only when:
 *   - it is an ELF32 little-endian ET_DYN for Xtensa (EM 94), headers inside the file;
 *   - every section lies inside the file, every name and string is terminated inside
 *     its table, every link points at a table of the right type;
 *   - it has exactly one .text, and .data / .rodata / .data.rel.ro / .bss at most once;
 *     sizes are within the limits; no global constructors (.init_array, .ctors) and no
 *     thread-local storage, which the loader would silently skip;
 *   - every relocation is NONE, RTLD, GLOB_DAT, JMP_SLOT or RELATIVE (the ones the
 *     loader implements), writes inside a section it loads, and a RELATIVE value points
 *     inside one too;
 *   - every imported symbol is in the symbol list of the app's ABI version (expert
 *     symbols only when its note says so), and data symbols are not exported;
 *   - the .giii.abi note has this OS's major, a minor it has, and that minor's hash.
 * Portable: the host tests and the fuzzer run it on real ESP32-S3 builds.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define GIII_NATIVE_MAX_IMPORTS 128

typedef struct {
    uint32_t max_text;   /* bytes of .text (default 256 KB) */
    uint32_t max_data;   /* .data + .rodata + .data.rel.ro + .bss (default 256 KB) */
    uint32_t max_relocs; /* per relocation section (default 4096) */
} giii_native_limits_t;

typedef struct {
    uint16_t abi_major, abi_minor;
    bool expert;         /* the note asks for the expert API */
    bool uses_expert;    /* and it imports expert symbols */
    uint32_t text_bytes; /* executable memory the loader will take */
    uint32_t data_bytes; /* RAM the loader will take */
    uint32_t entry;      /* offset of giii_native_main in .text */
    uint16_t imports;    /* distinct symbols resolved by name */
} giii_native_info_t;

void giii_native_default_limits(giii_native_limits_t *l);
giii_err_t giii_native_inspect(const uint8_t *elf, size_t len, const giii_native_limits_t *lim,
                               giii_native_info_t *info, char *why, size_t why_len);

/* The device's ABI: what giii_native_inspect accepts. */
uint16_t giii_native_abi_minor(void); /* major is GIII_NATIVE_ABI_MAJOR */
/* Symbol lookup for the loader's resolver (NULL when the name is not exported). */
void *giii_native_symbol(const char *name, bool expert);
/* 16-byte hash of the symbol list of ABI 1.<minor> (false: no such minor). */
bool giii_native_symbols_hash(uint16_t minor, uint8_t out[16]);

#ifdef __cplusplus
}
#endif
