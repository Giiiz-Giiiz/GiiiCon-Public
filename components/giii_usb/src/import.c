#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/usb/msc.h"

#define STAGED "/staging/import.giii"

static bool ends_with(const char *s, const char *suffix)
{
    size_t n = strlen(s);
    size_t k = strlen(suffix);
    if (n < k) {
        return false;
    }
    for (size_t i = 0; i < k; i++) {
        if (tolower((unsigned char)s[n - k + i]) != suffix[i]) {
            return false;
        }
    }
    return true;
}

static bool aux_name(const char *n)
{
    static const char *exact[] = {".DS_Store",       ".Trashes",
                                  ".Spotlight-V100", ".fseventsd",
                                  ".TemporaryItems", "Thumbs.db",
                                  "desktop.ini",     "System Volume Information",
                                  "$RECYCLE.BIN",    ".metadata_never_index"};
    if (strncmp(n, "._", 2) == 0 || strncmp(n, "~$", 2) == 0) {
        return true; /* macOS AppleDouble, Office lock files */
    }
    for (size_t i = 0; i < sizeof(exact) / sizeof(exact[0]); i++) {
        if (strcmp(n, exact[i]) == 0) {
            return true;
        }
    }
    return false;
}

static bool partial_name(const char *n)
{
    return ends_with(n, ".part") || ends_with(n, ".tmp") || ends_with(n, ".crdownload") ||
           ends_with(n, ".download") || ends_with(n, ".partial");
}

bool giii_usb_is_native(const giii_manifest_t *mf)
{
    /* native-builtin entries are firmware code; native-elf brings its own machine code */
    return strcmp(mf->runtime, "native-elf") == 0 || mf->type == GIII_PKG_EXTENSION;
}

typedef struct {
    giii_import_list_t *out;
} scan_ctx_t;

static int collect(void *ctx, const char *name, bool is_dir, uint64_t size)
{
    scan_ctx_t *c = ctx;
    giii_import_list_t *l = c->out;
    if (is_dir) {
        if (aux_name(name)) {
            l->aux++;
        }
        return 0; /* done/, rejected/ and the PC's folders are not scanned */
    }
    if (l->count >= GIII_IMPORT_MAX) {
        l->overflow++;
        return 0;
    }
    giii_import_item_t *it = &l->items[l->count++];
    memset(it, 0, sizeof(*it));
    if (strlen(name) >= sizeof(it->name)) {
        it->status = GIII_IMPORT_NOT_PKG;
        (void)snprintf(it->name, sizeof(it->name), "%.60s...", name);
        (void)snprintf(it->why, sizeof(it->why), "file name too long");
        return 0;
    }
    (void)snprintf(it->name, sizeof(it->name), "%s", name);
    it->size = size > UINT32_MAX ? UINT32_MAX : (uint32_t)size;
    if (aux_name(name)) {
        it->status = GIII_IMPORT_AUX;
    } else if (partial_name(name) || size == 0) {
        it->status = GIII_IMPORT_PARTIAL;
        (void)snprintf(it->why, sizeof(it->why), "copy not finished");
    } else if (!ends_with(name, ".giii")) {
        it->status = GIII_IMPORT_NOT_PKG;
        (void)snprintf(it->why, sizeof(it->why), "not a .giii package");
    } else {
        it->status = GIII_IMPORT_READY; /* validated below */
    }
    return 0;
}

static void validate(const giii_fs_t *vol, const char *dir, bool unclean, giii_import_item_t *it)
{
    char path[160];
    (void)snprintf(path, sizeof(path), "%s/%s", strcmp(dir, "/") == 0 ? "" : dir, it->name);
    giii_pkg_t *pkg = calloc(1, sizeof(*pkg));
    giii_manifest_t *mf = calloc(1, sizeof(*mf));
    giii_err_t err = pkg != NULL && mf != NULL ? GIII_OK : GIII_ERR_NO_MEM;
    if (err == GIII_OK) {
        err = giii_pkg_open(pkg, vol, path, it->why, sizeof(it->why));
    }
    if (err == GIII_OK) {
        err = giii_manifest_parse(pkg->manifest, pkg->manifest_len, mf, it->why, sizeof(it->why));
    }
    if (err != GIII_OK) {
        /* A torn copy (cable pulled) looks corrupt; say so, and leave it to be copied again. */
        it->status = unclean ? GIII_IMPORT_PARTIAL : GIII_IMPORT_CORRUPT;
        if (unclean) {
            (void)snprintf(it->why, sizeof(it->why), "incomplete (removed without eject)");
        }
    } else {
        (void)snprintf(it->id, sizeof(it->id), "%s", mf->id);
        (void)snprintf(it->version, sizeof(it->version), "%s", mf->version_str);
        (void)snprintf(it->name_en, sizeof(it->name_en), "%s", mf->name_en);
        (void)snprintf(it->key, sizeof(it->key), "%s", pkg->key_id);
        it->type = mf->type;
        it->is_signed = pkg->is_signed;
        it->native = giii_usb_is_native(mf);
        memcpy(it->sha256, pkg->archive_sha256, sizeof(it->sha256));
    }
    if (pkg != NULL) {
        giii_pkg_close(pkg);
    }
    free(pkg);
    free(mf);
}

giii_err_t giii_import_scan(const giii_fs_t *vol, const char *dir, bool unclean,
                            giii_import_list_t *out)
{
    memset(out, 0, sizeof(*out));
    scan_ctx_t c = {.out = out};
    giii_err_t err = vol->list(vol->ctx, dir, collect, &c);
    if (err != GIII_OK) {
        return err;
    }
    for (uint8_t i = 0; i < out->count; i++) {
        giii_import_item_t *it = &out->items[i];
        if (it->status == GIII_IMPORT_READY) {
            validate(vol, dir, unclean, it);
        }
        switch (it->status) {
        case GIII_IMPORT_READY:
            out->ready++;
            break;
        case GIII_IMPORT_PARTIAL:
            out->partial++;
            break;
        case GIII_IMPORT_AUX:
            out->aux++;
            break;
        case GIII_IMPORT_CORRUPT:
            out->corrupt++;
            break;
        default:
            out->not_pkg++;
            break;
        }
    }
    return GIII_OK;
}

uint32_t giii_import_needs(const giii_import_item_t *it)
{
    uint32_t n = 0;
    if (it->native) {
        n |= GIII_IMPORT_OK_NATIVE;
    }
    if (!it->is_signed) {
        n |= GIII_IMPORT_OK_UNSIGNED;
    }
    return n;
}

static giii_err_t copy_file(const giii_fs_t *from, const char *src, const giii_fs_t *to,
                            const char *dst)
{
    int in = from->open(from->ctx, src, GIII_FS_READ);
    if (in < 0) {
        return (giii_err_t)in;
    }
    int out = to->open(to->ctx, dst, GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_TRUNCATE);
    if (out < 0) {
        (void)from->close(from->ctx, in);
        return (giii_err_t)out;
    }
    uint8_t *buf = malloc(1024);
    giii_err_t err = buf != NULL ? GIII_OK : GIII_ERR_NO_MEM;
    while (err == GIII_OK) {
        long n = from->read(from->ctx, in, buf, 1024);
        if (n < 0) {
            err = (giii_err_t)n;
        } else if (n == 0) {
            break;
        } else {
            err = giii_fs_write_all(to, out, buf, (size_t)n);
        }
    }
    free(buf);
    if (err == GIII_OK) {
        err = to->sync(to->ctx, out);
    }
    (void)from->close(from->ctx, in);
    (void)to->close(to->ctx, out);
    if (err != GIII_OK) {
        (void)to->unlink(to->ctx, dst);
    }
    return err;
}

static void move_to(const giii_fs_t *vol, const char *dir, const char *sub,
                    const giii_import_item_t *it, const char *reason)
{
    const char *d = strcmp(dir, "/") == 0 ? "" : dir;
    char folder[96];
    char src[160];
    char dst[200];
    (void)snprintf(folder, sizeof(folder), "%s/%s", d, sub);
    (void)snprintf(src, sizeof(src), "%s/%s", d, it->name);
    (void)snprintf(dst, sizeof(dst), "%s/%s", folder, it->name);
    (void)giii_fs_mkdirs(vol, folder);
    (void)vol->unlink(vol->ctx, dst);
    if (vol->rename(vol->ctx, src, dst) != GIII_OK) {
        return;
    }
    if (reason != NULL) {
        char txt[210];
        (void)snprintf(txt, sizeof(txt), "%s.txt", dst);
        int fd = vol->open(vol->ctx, txt, GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_TRUNCATE);
        if (fd >= 0) {
            (void)giii_fs_write_all(vol, fd, reason, strlen(reason));
            (void)vol->sync(vol->ctx, fd);
            (void)vol->close(vol->ctx, fd);
        }
    }
}

giii_err_t giii_import_apply(const giii_fs_t *vol, const char *dir, giii_pkgmgr_t *pm,
                             giii_import_item_t *it, uint32_t consent)
{
    if (it->status != GIII_IMPORT_READY) {
        return GIII_ERR_STATE;
    }
    uint32_t missing = giii_import_needs(it) & ~consent;
    if (missing != 0) {
        (void)snprintf(it->why, sizeof(it->why), "%s",
                       (missing & GIII_IMPORT_OK_NATIVE) ? "native code needs its own approval"
                                                         : "unsigned package needs approval");
        return GIII_ERR_DENIED;
    }
    char src[160];
    (void)snprintf(src, sizeof(src), "%s/%s", strcmp(dir, "/") == 0 ? "" : dir, it->name);
    (void)giii_fs_mkdirs(pm->fs, "/staging");
    giii_err_t err = copy_file(vol, src, pm->fs, STAGED);
    if (err != GIII_OK) {
        (void)snprintf(it->why, sizeof(it->why), "could not copy the file (%s)",
                       giii_err_name(err));
        return err;
    }
    /* The PC can still rewrite the file between the scan (and the owner's answer) and this copy:
     * install only the exact archive the consent was given for. */
    giii_install_opts_t opts = {.origin = GIII_ORIGIN_LOCAL,
                                .expected_sha256 = it->sha256,
                                .allow_publisher_change =
                                    (consent & GIII_IMPORT_OK_PUBLISHER) != 0};
    giii_install_result_t *res = calloc(1, sizeof(*res));
    if (res == NULL) {
        (void)pm->fs->unlink(pm->fs->ctx, STAGED);
        return GIII_ERR_NO_MEM;
    }
    /* The package manager re-verifies the staged copy: that copy is what gets installed. */
    err = giii_pkgmgr_install(pm, STAGED, &opts, res);
    (void)pm->fs->unlink(pm->fs->ctx, STAGED);
    if (err == GIII_OK) {
        it->status = GIII_IMPORT_INSTALLED;
        (void)snprintf(it->why, sizeof(it->why), "%s", res->updated ? "updated" : "installed");
        move_to(vol, dir, "done", it, NULL);
    } else {
        (void)snprintf(it->why, sizeof(it->why), "%.127s", res->why);
        /* Refusals the owner can still lift (publisher change, space) keep the file in place. */
        if (err != GIII_ERR_DENIED && err != GIII_ERR_NO_SPACE && err != GIII_ERR_EXISTS) {
            it->status = GIII_IMPORT_REJECTED;
            move_to(vol, dir, "rejected", it, res->why);
        }
    }
    free(res);
    return err;
}
