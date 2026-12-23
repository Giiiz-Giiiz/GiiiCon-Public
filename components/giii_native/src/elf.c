#include "giii/native/elf.h"
#include "giii/native/runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ELF constants (only what this checker needs) */
#define EM_XTENSA 94
#define ET_DYN 3
#define SHT_PROGBITS 1
#define SHT_SYMTAB 2
#define SHT_STRTAB 3
#define SHT_RELA 4
#define SHT_NOBITS 8
#define SHT_DYNSYM 11
#define SHT_INIT_ARRAY 14
#define SHT_FINI_ARRAY 15
#define SHT_PREINIT_ARRAY 16
#define SHF_WRITE 0x1u
#define SHF_ALLOC 0x2u
#define SHF_EXECINSTR 0x4u
#define SHF_TLS 0x400u
#define SHN_UNDEF 0
#define STT_OBJECT 1

#define R_XTENSA_NONE 0
#define R_XTENSA_RTLD 2
#define R_XTENSA_GLOB_DAT 3
#define R_XTENSA_JMP_SLOT 4
#define R_XTENSA_RELATIVE 5

#define MAX_SECTIONS 64

typedef struct {
    uint32_t name, type, flags, addr, offset, size, link, info, align, entsize;
} shdr_t;

/* the sections the loader copies into memory (esp_elf.c, esp_elf_load_section) */
enum { L_TEXT, L_DATA, L_RODATA, L_DRLRO, L_BSS, L_COUNT };

typedef struct {
    const uint8_t *elf;
    size_t len;
    uint16_t shnum;
    shdr_t sh[MAX_SECTIONS];
    const char *shstr;
    uint32_t shstr_len;
    int loaded[L_COUNT]; /* section index or -1 */
    char *why;
    size_t why_len;
} ctx_t;

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static bool in_file(const ctx_t *c, uint32_t off, uint32_t size)
{
    return (uint64_t)off + size <= c->len;
}

static giii_err_t refuse(ctx_t *c, giii_err_t err, const char *fmt, const char *a, uint32_t b)
{
    (void)snprintf(c->why, c->why_len, fmt, a, b);
    return err;
}

/* A NUL-terminated string at `off` inside table section `tab`. */
static const char *str_at(const ctx_t *c, int tab, uint32_t off)
{
    const shdr_t *t = &c->sh[tab];
    if (t->type != SHT_STRTAB || off >= t->size) {
        return NULL;
    }
    const char *s = (const char *)c->elf + t->offset + off;
    return memchr(s, '\0', t->size - off) != NULL ? s : NULL;
}

void giii_native_default_limits(giii_native_limits_t *l)
{
    l->max_text = 256u * 1024u;
    l->max_data = 256u * 1024u;
    l->max_relocs = 4096;
}

static giii_err_t headers(ctx_t *c)
{
    const uint8_t *e = c->elf;
    if (c->len < 52 || memcmp(e,
                              "\x7f"
                              "ELF",
                              4) != 0) {
        return refuse(c, GIII_ERR_CORRUPT, "not an ELF file%s", "", 0);
    }
    if (e[4] != 1 || e[5] != 1 || e[6] != 1) {
        return refuse(c, GIII_ERR_INCOMPATIBLE, "not a 32-bit little-endian ELF%s", "", 0);
    }
    if (rd16(e + 18) != EM_XTENSA) {
        return refuse(c, GIII_ERR_INCOMPATIBLE,
                      "built for machine %s%u, not Xtensa (ESP32-S3); use the SDK template", "",
                      rd16(e + 18));
    }
    if (rd16(e + 16) != ET_DYN) {
        return refuse(c, GIII_ERR_INCOMPATIBLE,
                      "ELF type %s%u: link it as a shared object (-shared -fPIC)", "",
                      rd16(e + 16));
    }
    uint32_t shoff = rd32(e + 32);
    uint16_t shentsize = rd16(e + 46), shnum = rd16(e + 48), shstrndx = rd16(e + 50);
    if (shentsize != 40 || shnum == 0 || shnum > MAX_SECTIONS || (shoff & 3) != 0 ||
        !in_file(c, shoff, (uint32_t)shnum * 40u)) {
        return refuse(c, GIII_ERR_CORRUPT, "section headers are missing or outside the file%s", "",
                      0);
    }
    c->shnum = shnum;
    for (uint16_t i = 0; i < shnum; i++) {
        const uint8_t *p = e + shoff + (size_t)i * 40u;
        shdr_t *s = &c->sh[i];
        s->name = rd32(p);
        s->type = rd32(p + 4);
        s->flags = rd32(p + 8);
        s->addr = rd32(p + 12);
        s->offset = rd32(p + 16);
        s->size = rd32(p + 20);
        s->link = rd32(p + 24);
        s->info = rd32(p + 28);
        s->align = rd32(p + 32);
        s->entsize = rd32(p + 36);
        if (s->type != SHT_NOBITS && s->type != 0 && !in_file(c, s->offset, s->size)) {
            return refuse(c, GIII_ERR_CORRUPT, "section %s%u lies outside the file", "", i);
        }
        if ((uint64_t)s->addr + s->size > UINT32_MAX) {
            return refuse(c, GIII_ERR_CORRUPT, "section %s%u wraps the address space", "", i);
        }
    }
    if (shstrndx >= shnum || c->sh[shstrndx].type != SHT_STRTAB) {
        return refuse(c, GIII_ERR_CORRUPT, "no section name table%s", "", 0);
    }
    c->shstr = (const char *)e + c->sh[shstrndx].offset;
    c->shstr_len = c->sh[shstrndx].size;
    for (uint16_t i = 0; i < shnum; i++) {
        if (str_at(c, shstrndx, c->sh[i].name) == NULL) {
            return refuse(c, GIII_ERR_CORRUPT, "section %s%u has a bad name", "", i);
        }
    }
    return GIII_OK;
}

static const char *sec_name(const ctx_t *c, int i)
{
    return c->shstr + c->sh[i].name;
}

static giii_err_t sections(ctx_t *c, const giii_native_limits_t *lim, giii_native_info_t *info)
{
    static const char *const names[L_COUNT] = {".text", ".data", ".rodata", ".data.rel.ro", ".bss"};
    for (int k = 0; k < L_COUNT; k++) {
        c->loaded[k] = -1;
    }
    for (int i = 0; i < c->shnum; i++) {
        const shdr_t *s = &c->sh[i];
        const char *n = sec_name(c, i);
        if (s->type == SHT_INIT_ARRAY || s->type == SHT_FINI_ARRAY ||
            s->type == SHT_PREINIT_ARRAY || strcmp(n, ".ctors") == 0 || strcmp(n, ".dtors") == 0) {
            return refuse(c, GIII_ERR_UNSUPPORTED,
                          "%s: global constructors / destructors are not run by the loader; "
                          "initialise in giii_native_main",
                          n, 0);
        }
        if ((s->flags & SHF_TLS) != 0) {
            return refuse(c, GIII_ERR_UNSUPPORTED, "%s: thread-local storage is not supported", n,
                          0);
        }
        for (int k = 0; k < L_COUNT; k++) {
            if (strcmp(n, names[k]) != 0 || (s->flags & SHF_ALLOC) == 0) {
                continue;
            }
            bool ok = k == L_BSS    ? s->type == SHT_NOBITS && (s->flags & SHF_WRITE) != 0
                      : k == L_TEXT ? s->type == SHT_PROGBITS && (s->flags & SHF_EXECINSTR) != 0
                      : k == L_DATA ? s->type == SHT_PROGBITS && (s->flags & SHF_WRITE) != 0
                                    : s->type == SHT_PROGBITS;
            if (!ok) {
                return refuse(c, GIII_ERR_CORRUPT, "%s has the wrong type or flags", n, 0);
            }
            if (c->loaded[k] >= 0) {
                return refuse(c, GIII_ERR_CORRUPT, "%s appears twice", n, 0);
            }
            c->loaded[k] = i;
        }
    }
    if (c->loaded[L_TEXT] < 0 || c->sh[c->loaded[L_TEXT]].size == 0) {
        return refuse(c, GIII_ERR_CORRUPT, "no .text section%s", "", 0);
    }
    uint64_t data = 0;
    for (int k = L_DATA; k < L_COUNT; k++) {
        data += c->loaded[k] >= 0 ? c->sh[c->loaded[k]].size : 0;
    }
    uint32_t text = c->sh[c->loaded[L_TEXT]].size;
    if (text > lim->max_text) {
        return refuse(c, GIII_ERR_NO_SPACE, ".text is %s%u bytes; the limit is 256 KB", "", text);
    }
    if (data > lim->max_data) {
        return refuse(c, GIII_ERR_NO_SPACE,
                      "data (.data .rodata .bss) is %s%u bytes; the limit is 256 KB", "",
                      (uint32_t)data);
    }
    /* the loaded sections must not overlap: the loader maps an address to the first match */
    for (int a = 0; a < L_COUNT; a++) {
        for (int b = a + 1; b < L_COUNT; b++) {
            if (c->loaded[a] < 0 || c->loaded[b] < 0) {
                continue;
            }
            const shdr_t *x = &c->sh[c->loaded[a]], *y = &c->sh[c->loaded[b]];
            if (x->addr < y->addr + y->size && y->addr < x->addr + x->size) {
                return refuse(c, GIII_ERR_CORRUPT, "%s overlaps another loaded section", names[a],
                              0);
            }
        }
    }
    info->text_bytes = (text + 3u) & ~3u;
    info->data_bytes = (uint32_t)data;
    return GIII_OK;
}

/* Inside a section the loader copies, with `size` bytes from `addr`. */
static bool loaded_at(const ctx_t *c, uint32_t addr, uint32_t size)
{
    for (int k = 0; k < L_COUNT; k++) {
        if (c->loaded[k] < 0) {
            continue;
        }
        const shdr_t *s = &c->sh[c->loaded[k]];
        if (addr >= s->addr && (uint64_t)addr + size <= (uint64_t)s->addr + s->size) {
            return true;
        }
    }
    return false;
}

/* The word the file holds at loaded address `addr` (0 inside .bss). */
static uint32_t word_at(const ctx_t *c, uint32_t addr)
{
    for (int k = 0; k < L_COUNT; k++) {
        if (c->loaded[k] < 0) {
            continue;
        }
        const shdr_t *s = &c->sh[c->loaded[k]];
        if (addr >= s->addr && (uint64_t)addr + 4 <= (uint64_t)s->addr + s->size) {
            return s->type == SHT_NOBITS ? 0 : rd32(c->elf + s->offset + (addr - s->addr));
        }
    }
    return 0;
}

static giii_err_t abi_note(ctx_t *c, giii_native_info_t *info)
{
    int note = -1;
    for (int i = 0; i < c->shnum; i++) {
        if (strcmp(sec_name(c, i), ".giii.abi") == 0) {
            note = i;
        }
    }
    if (note < 0 || c->sh[note].type != SHT_PROGBITS ||
        c->sh[note].size != sizeof(giii_native_abi_t)) {
        return refuse(c, GIII_ERR_INCOMPATIBLE,
                      "no .giii.abi note: build with the SDK (GIII_NATIVE_ABI_NOTE)%s", "", 0);
    }
    giii_native_abi_t n;
    memcpy(&n, c->elf + c->sh[note].offset, sizeof(n));
    if (memcmp(n.magic, "GNA1", 4) != 0) {
        return refuse(c, GIII_ERR_INCOMPATIBLE, "the .giii.abi note is not GNA1%s", "", 0);
    }
    info->abi_major = n.major;
    info->abi_minor = n.minor;
    info->expert = n.expert != 0;
    char want[48];
    (void)snprintf(want, sizeof(want), "%u.%u", (unsigned)n.major, (unsigned)n.minor);
    if (n.major != GIII_NATIVE_ABI_MAJOR) {
        return refuse(c, GIII_ERR_INCOMPATIBLE,
                      "built for native ABI %s; this OS has ABI %u.x (needs SDK 1.x)", want,
                      GIII_NATIVE_ABI_MAJOR);
    }
    if (n.minor > giii_native_abi_minor()) {
        return refuse(c, GIII_ERR_INCOMPATIBLE,
                      "needs native ABI %s; this OS has 1.%u: update the OS", want,
                      giii_native_abi_minor());
    }
    uint8_t h[16];
    if (!giii_native_symbols_hash(n.minor, h) || memcmp(h, n.symbols, 16) != 0) {
        return refuse(c, GIII_ERR_INCOMPATIBLE,
                      "symbol list of ABI %s differs from this OS's (modified or pre-release "
                      "SDK)",
                      want, 0);
    }
    return GIII_OK;
}

/* Is `name` importable by an app of ABI 1.<minor> (expert names only with the note)? */
static bool importable(const char *name, const giii_native_info_t *info, bool *expert)
{
    size_t n = 0;
    const giii_native_export_t *ex = giii_native_exports(&n);
    for (size_t i = 0; i < n; i++) {
        if (strcmp(ex[i].name, name) == 0) {
            *expert = ex[i].expert;
            return ex[i].expert ? info->expert : ex[i].since_minor <= info->abi_minor;
        }
    }
    return false;
}

static giii_err_t relocations(ctx_t *c, const giii_native_limits_t *lim, giii_native_info_t *info)
{
    uint32_t total = 0; /* the limit is for the whole image, not per section */
    for (int i = 0; i < c->shnum; i++) {
        const shdr_t *r = &c->sh[i];
        if (r->type != SHT_RELA) {
            continue;
        }
        const char *rn = sec_name(c, i);
        if (r->entsize != 12 || r->size % 12 != 0 || r->link >= c->shnum) {
            return refuse(c, GIII_ERR_CORRUPT, "%s is malformed", rn, 0);
        }
        const shdr_t *sym = &c->sh[r->link];
        if ((sym->type != SHT_DYNSYM && sym->type != SHT_SYMTAB) || sym->entsize != 16 ||
            sym->size % 16 != 0 || sym->link >= c->shnum || c->sh[sym->link].type != SHT_STRTAB) {
            return refuse(c, GIII_ERR_CORRUPT, "%s points at a bad symbol table", rn, 0);
        }
        uint32_t nsym = sym->size / 16, n = r->size / 12;
        total += n;
        if (n > lim->max_relocs || total > lim->max_relocs) {
            return refuse(c, GIII_ERR_NO_SPACE, "%s brings the relocations to %u", rn, total);
        }
        for (uint32_t k = 0; k < n; k++) {
            const uint8_t *p = c->elf + r->offset + (size_t)k * 12u;
            uint32_t off = rd32(p), rinfo = rd32(p + 4);
            uint32_t type = rinfo & 0xFF, si = rinfo >> 8;
            if (type != R_XTENSA_NONE && type != R_XTENSA_RTLD && type != R_XTENSA_GLOB_DAT &&
                type != R_XTENSA_JMP_SLOT && type != R_XTENSA_RELATIVE) {
                return refuse(c, GIII_ERR_UNSUPPORTED,
                              "unknown relocation type %s%u: build with the SDK template "
                              "(-fPIC -shared -mlongcalls)",
                              "", type);
            }
            if (si >= nsym) {
                return refuse(c, GIII_ERR_CORRUPT, "%s: symbol index out of range", rn, 0);
            }
            if (type == R_XTENSA_NONE || type == R_XTENSA_RTLD) {
                continue; /* the loader writes nothing for these */
            }
            if (!loaded_at(c, off, 4)) {
                return refuse(c, GIII_ERR_CORRUPT,
                              "%s writes to 0x%x, outside the sections the loader copies", rn, off);
            }
            const uint8_t *s = c->elf + sym->offset + (size_t)si * 16u;
            uint32_t value = rd32(s + 4);
            uint8_t st_type = s[12] & 0xF;
            uint16_t shndx = rd16(s + 14);
            const char *name = str_at(c, (int)sym->link, rd32(s));
            if (name == NULL || strlen(name) > 63) {
                return refuse(c, GIII_ERR_CORRUPT, "%s: bad symbol name", rn, 0);
            }
            if (type == R_XTENSA_RELATIVE) {
                if (name[0] != '\0') {
                    return refuse(c, GIII_ERR_UNSUPPORTED, "RELATIVE relocation against %s", name,
                                  0);
                }
                uint32_t target = word_at(c, off) + rd32(p + 8);
                if (!loaded_at(c, target, 1)) {
                    return refuse(c, GIII_ERR_CORRUPT,
                                  "%sa pointer to 0x%x leads outside the loaded sections", "",
                                  target);
                }
                continue;
            }
            if (type == R_XTENSA_GLOB_DAT && shndx != SHN_UNDEF) {
                return refuse(c, GIII_ERR_UNSUPPORTED,
                              "exported data symbol %s: make it static or hidden "
                              "(-fvisibility=hidden)",
                              name, 0);
            }
            if (type == R_XTENSA_JMP_SLOT && shndx != SHN_UNDEF && value != 0) {
                if (!loaded_at(c, value, 1) || st_type == STT_OBJECT) {
                    return refuse(c, GIII_ERR_CORRUPT, "%s points outside .text", name, 0);
                }
                continue; /* the app's own function */
            }
            bool expert = false;
            if (!importable(name, info, &expert)) {
                bool is_expert = giii_native_symbol(name, true) != NULL;
                return refuse(c, GIII_ERR_INCOMPATIBLE,
                              is_expert ? "imports %s, an expert API symbol, without the expert "
                                          "note (GIII_NATIVE_ABI_NOTE(1))"
                                        : "imports %s, which native ABI 1.0 does not export "
                                          "(sdk/native/symbols.txt)",
                              name, 0);
            }
            info->uses_expert = info->uses_expert || expert;
            info->imports++;
        }
    }
    return GIII_OK;
}

giii_err_t giii_native_inspect(const uint8_t *elf, size_t len, const giii_native_limits_t *lim,
                               giii_native_info_t *info, char *why, size_t why_len)
{
    giii_native_limits_t def;
    if (lim == NULL) {
        giii_native_default_limits(&def);
        lim = &def;
    }
    memset(info, 0, sizeof(*info));
    if (elf == NULL || len > (64u << 20)) {
        (void)snprintf(why, why_len, "no ELF");
        return GIII_ERR_INVALID_ARG;
    }
    ctx_t *c = calloc(1, sizeof(*c)); /* ~2.7 KB: neither static RAM nor the OS task's stack */
    if (c == NULL) {
        return GIII_ERR_NO_MEM;
    }
    c->elf = elf;
    c->len = len;
    c->why = why;
    c->why_len = why_len;
    giii_err_t err = headers(c);
    if (err == GIII_OK) {
        err = sections(c, lim, info);
    }
    if (err == GIII_OK) {
        err = abi_note(c, info);
    }
    if (err == GIII_OK) {
        err = relocations(c, lim, info);
    }
    if (err == GIII_OK) {
        uint32_t entry = rd32(elf + 24);
        const shdr_t *t = &c->sh[c->loaded[L_TEXT]];
        if (entry < t->addr || entry >= t->addr + t->size) {
            err = refuse(c, GIII_ERR_CORRUPT,
                         "entry 0x%s%x is not in .text: link with -e giii_native_main", "", entry);
        } else {
            info->entry = entry - t->addr;
        }
    }
    free(c);
    return err;
}
