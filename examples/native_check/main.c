/*
 * giii_native_check: runs the device's own native ELF checker (#11) on files, so an app
 * can be checked before it goes to a device (sdk/native/template: `make check`).
 *
 *   build/host/giii_native_check app.elf...
 */
#include <stdio.h>
#include <stdlib.h>

#include "giii/native/elf.h"
#include "giii/native/runtime.h"

int main(int argc, char **argv)
{
    int bad = 0;
    for (int i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        if (f == NULL) {
            (void)fprintf(stderr, "%s: cannot open\n", argv[i]);
            bad++;
            continue;
        }
        (void)fseek(f, 0, SEEK_END);
        long n = ftell(f);
        (void)fseek(f, 0, SEEK_SET);
        uint8_t *b = n > 0 ? malloc((size_t)n) : NULL;
        size_t got = b != NULL ? fread(b, 1, (size_t)n, f) : 0;
        (void)fclose(f);
        char why[200] = "";
        giii_native_info_t info;
        giii_err_t err = got == (size_t)n
                             ? giii_native_inspect(b, got, NULL, &info, why, sizeof(why))
                             : GIII_ERR_IO;
        if (err == GIII_OK) {
            (void)printf("%s: OK  ABI %u.%u%s, %u B code, %u B data, %u imports\n", argv[i],
                         info.abi_major, info.abi_minor, info.expert ? " +expert" : "",
                         (unsigned)info.text_bytes, (unsigned)info.data_bytes, info.imports);
        } else {
            (void)printf("%s: REFUSED (%s) %s\n", argv[i], giii_err_name(err), why);
            bad++;
        }
        free(b);
    }
    if (argc < 2) {
        (void)fprintf(stderr, "usage: %s app.elf...\n", argv[0]);
        return 2;
    }
    return bad != 0;
}
