#include "giii/index/index.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "giii/crypto.h"
#include "giii/json.h"
#include "giii/pkg/manifest.h"

static const char DOMAIN[] = "GIIICON-INDEX-V1"; /* + NUL, as in index.py */
#define DOMAIN_LEN (sizeof(DOMAIN))              /* includes the NUL */
#define ROOT_CHAIN_MAX 16
#define TOKENS 4096

uint32_t giii_idx_max_len(uint8_t role)
{
    switch (role) {
    case GIII_IDX_ROOT:
        return 8192;
    case GIII_IDX_TIMESTAMP:
        return 2048;
    case GIII_IDX_SNAPSHOT:
        return 16384;
    case GIII_IDX_TARGETS:
        return 65536;
    default:
        return 0;
    }
}

static uint32_t file_max(uint8_t role)
{
    return giii_idx_max_len(role) + 12u + GIII_IDX_MAX_SIGS * 80u;
}

static giii_err_t fail(giii_index_t *x, giii_err_t err, const char *fmt, const char *arg)
{
    (void)snprintf(x->why, sizeof(x->why), fmt, arg != NULL ? arg : "");
    return err;
}

/* --- envelope ------------------------------------------------------------------------------ */

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

giii_err_t giii_gix_open(const uint8_t *blob, size_t len, uint8_t role, giii_gix_t *out)
{
    if (len < 12 || memcmp(blob, "GIX1", 4) != 0 || blob[4] != role || blob[6] != 0 ||
        blob[7] != 0) {
        return GIII_ERR_CORRUPT;
    }
    uint8_t n = blob[5];
    uint32_t pl = rd32(blob + 8);
    if (n == 0 || n > GIII_IDX_MAX_SIGS || pl > giii_idx_max_len(role)) {
        return GIII_ERR_OVERFLOW;
    }
    if ((uint64_t)len != 12u + (uint64_t)pl + (uint64_t)n * 80u) {
        return GIII_ERR_CORRUPT;
    }
    out->role = role;
    out->payload = blob + 12;
    out->len = pl;
    out->nsig = n;
    out->sigs = blob + 12 + pl;
    return GIII_OK;
}

/* --- JSON helpers ---------------------------------------------------------------------------- */

typedef struct {
    giii_json_t j;
    giii_json_tok_t *toks;
} doc_t;

static giii_err_t doc_open(doc_t *d, const giii_gix_t *g, const char *type)
{
    d->toks = malloc(sizeof(giii_json_tok_t) * TOKENS);
    if (d->toks == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_err_t err = giii_json_parse(&d->j, (const char *)g->payload, g->len, d->toks, TOKENS, 8);
    if (err == GIII_OK && (d->toks[0].type != GIII_JSON_OBJECT ||
                           !giii_json_eq(&d->j, giii_json_find(&d->j, 0, "type"), type))) {
        err = GIII_ERR_CORRUPT;
    }
    if (err != GIII_OK) {
        free(d->toks);
        d->toks = NULL;
    }
    return err == GIII_ERR_INVALID_ARG ? GIII_ERR_CORRUPT : err;
}

static void doc_close(doc_t *d)
{
    free(d->toks);
    d->toks = NULL;
}

static bool j_u32(const doc_t *d, int obj, const char *k, uint32_t *out)
{
    int t = giii_json_find(&d->j, obj, k);
    return t >= 0 && giii_json_u32(&d->j, t, out) == GIII_OK;
}

static bool j_str(const doc_t *d, int obj, const char *k, char *out, size_t cap)
{
    int t = giii_json_find(&d->j, obj, k);
    if (t < 0 || d->j.toks[t].type != GIII_JSON_STRING) {
        return false;
    }
    return giii_json_str(&d->j, t, out, cap) == GIII_OK;
}

static bool hexn(const char *s, uint8_t *out, size_t n)
{
    if (strlen(s) != n * 2) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned v = 0;
        for (int k = 0; k < 2; k++) {
            char c = s[i * 2 + (size_t)k];
            unsigned dv;
            if (c >= '0' && c <= '9') {
                dv = (unsigned)(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                dv = (unsigned)(c - 'a' + 10);
            } else {
                return false;
            }
            v = v * 16 + dv;
        }
        out[i] = (uint8_t)v;
    }
    return true;
}

static bool keyid_parse(const char *s, uint8_t out[16])
{
    return strncmp(s, "ed25519:", 8) == 0 && hexn(s + 8, out, 16);
}

static bool j_sha(const doc_t *d, int obj, const char *k, uint8_t out[32])
{
    char h[72];
    return j_str(d, obj, k, h, sizeof(h)) && hexn(h, out, 32);
}

/* --- root --------------------------------------------------------------------------------- */

static int role_of(const char *name)
{
    static const char *names[] = {"", "root", "timestamp", "snapshot", "targets"};
    for (int i = 1; i < 5; i++) {
        if (strcmp(name, names[i]) == 0) {
            return i;
        }
    }
    return 0;
}

giii_err_t giii_idx_root_parse(const giii_gix_t *g, giii_idx_root_t *out)
{
    doc_t d;
    giii_err_t err = doc_open(&d, g, "root");
    if (err != GIII_OK) {
        return err;
    }
    memset(out, 0, sizeof(*out));
    uint32_t spec = 0, exp = 0;
    err = j_u32(&d, 0, "spec", &spec) && spec == 1 && j_u32(&d, 0, "version", &out->version) &&
                  out->version > 0 && j_u32(&d, 0, "expires", &exp)
              ? GIII_OK
              : GIII_ERR_CORRUPT;
    out->expires = exp;
    int keys = giii_json_find(&d.j, 0, "keys");
    int roles = giii_json_find(&d.j, 0, "roles");
    if (err == GIII_OK &&
        (keys < 0 || d.toks[keys].type != GIII_JSON_OBJECT || roles < 0 ||
         d.toks[roles].type != GIII_JSON_OBJECT || d.toks[keys].count > GIII_IDX_MAX_KEYS)) {
        err = GIII_ERR_CORRUPT;
    }
    for (uint32_t i = 0, t = (uint32_t)keys + 1; err == GIII_OK && i < d.toks[keys].count;
         i++, t = d.toks[t + 1].next) {
        char kid[64], pub[72];
        giii_idx_key_t *k = &out->keys[out->nkeys];
        if (giii_json_str(&d.j, (int)t, kid, sizeof(kid)) != GIII_OK ||
            giii_json_str(&d.j, (int)t + 1, pub, sizeof(pub)) != GIII_OK ||
            !keyid_parse(kid, k->id) || !hexn(pub, k->pub, 32)) {
            err = GIII_ERR_CORRUPT;
            break;
        }
        uint8_t h[32];
        giii_sha256(k->pub, 32, h);
        if (memcmp(h, k->id, 16) != 0) { /* the id must name that key */
            err = GIII_ERR_CORRUPT;
            break;
        }
        out->nkeys++;
    }
    for (uint32_t i = 0, t = (uint32_t)roles + 1; err == GIII_OK && i < d.toks[roles].count;
         i++, t = d.toks[t + 1].next) {
        char rn[16];
        int r = giii_json_str(&d.j, (int)t, rn, sizeof(rn)) == GIII_OK ? role_of(rn) : 0;
        int obj = (int)t + 1;
        int list = giii_json_find(&d.j, obj, "keys");
        uint32_t th = 0;
        if (r == 0 || !j_u32(&d, obj, "threshold", &th) || th == 0 || th > GIII_IDX_MAX_KEYS ||
            list < 0 || d.toks[list].type != GIII_JSON_ARRAY ||
            d.toks[list].count > GIII_IDX_MAX_KEYS) {
            err = GIII_ERR_CORRUPT;
            break;
        }
        giii_idx_role_t *ro = &out->roles[r];
        ro->threshold = (uint8_t)th;
        for (uint32_t k = 0; k < d.toks[list].count; k++) {
            char kid[64];
            uint8_t id[16];
            if (giii_json_str(&d.j, giii_json_index(&d.j, list, k), kid, sizeof(kid)) != GIII_OK ||
                !keyid_parse(kid, id)) {
                err = GIII_ERR_CORRUPT;
                break;
            }
            int idx = -1;
            for (uint8_t m = 0; m < out->nkeys; m++) {
                if (memcmp(out->keys[m].id, id, 16) == 0) {
                    idx = m;
                }
            }
            for (uint8_t m = 0; idx >= 0 && m < ro->nkeys; m++) {
                if (ro->key[m] == (uint8_t)idx) {
                    idx = -1; /* a key listed twice would count twice toward the threshold */
                }
            }
            if (idx < 0) {
                err = GIII_ERR_CORRUPT;
                break;
            }
            ro->key[ro->nkeys++] = (uint8_t)idx;
        }
    }
    for (int r = 1; err == GIII_OK && r < 5; r++) {
        if (out->roles[r].threshold == 0 || out->roles[r].nkeys < out->roles[r].threshold) {
            err = GIII_ERR_CORRUPT; /* every role must be satisfiable */
        }
    }
    doc_close(&d);
    return err;
}

giii_err_t giii_idx_check_sigs(const giii_gix_t *g, const giii_idx_root_t *root, uint8_t role)
{
    if (role < 1 || role > 4) {
        return GIII_ERR_INVALID_ARG;
    }
    uint8_t *msg = malloc(DOMAIN_LEN + 1 + g->len);
    if (msg == NULL) {
        return GIII_ERR_NO_MEM;
    }
    memcpy(msg, DOMAIN, DOMAIN_LEN);
    msg[DOMAIN_LEN] = role;
    memcpy(msg + DOMAIN_LEN + 1, g->payload, g->len);
    const giii_idx_role_t *ro = &root->roles[role];
    bool used[GIII_IDX_MAX_KEYS] = {false};
    uint8_t good = 0;
    for (uint8_t i = 0; i < g->nsig; i++) {
        const uint8_t *kid = g->sigs + (size_t)i * 80;
        for (uint8_t k = 0; k < ro->nkeys; k++) {
            const giii_idx_key_t *key = &root->keys[ro->key[k]];
            if (used[ro->key[k]] || memcmp(key->id, kid, 16) != 0) {
                continue;
            }
            if (giii_ed25519_verify(kid + 16, key->pub, msg, DOMAIN_LEN + 1 + g->len)) {
                used[ro->key[k]] = true; /* per key, not per list slot */
                good++;
            }
            break;
        }
    }
    free(msg);
    return good >= ro->threshold ? GIII_OK : GIII_ERR_DENIED;
}

/* --- timestamp / snapshot ------------------------------------------------------------------- */

static giii_err_t parse_timestamp(const giii_gix_t *g, giii_idx_timestamp_t *ts)
{
    doc_t d;
    giii_err_t err = doc_open(&d, g, "timestamp");
    if (err != GIII_OK) {
        return err;
    }
    uint32_t exp = 0;
    int s = giii_json_find(&d.j, 0, "snapshot");
    err = j_u32(&d, 0, "version", &ts->version) && j_u32(&d, 0, "expires", &exp) && s >= 0 &&
                  j_u32(&d, s, "version", &ts->snap_version) &&
                  j_u32(&d, s, "length", &ts->snap_len) && j_sha(&d, s, "sha256", ts->snap_sha) &&
                  ts->snap_len <= file_max(GIII_IDX_SNAPSHOT)
              ? GIII_OK
              : GIII_ERR_CORRUPT;
    ts->expires = exp;
    doc_close(&d);
    return err;
}

static giii_err_t parse_snapshot(const giii_gix_t *g, giii_idx_snapshot_t *sn)
{
    doc_t d;
    giii_err_t err = doc_open(&d, g, "snapshot");
    if (err != GIII_OK) {
        return err;
    }
    memset(sn, 0, sizeof(*sn));
    uint32_t exp = 0;
    int sh = giii_json_find(&d.j, 0, "shards");
    err = j_u32(&d, 0, "version", &sn->version) && j_u32(&d, 0, "expires", &exp) && sh >= 0 &&
                  d.toks[sh].type == GIII_JSON_ARRAY && d.toks[sh].count <= GIII_IDX_MAX_SHARDS
              ? GIII_OK
              : GIII_ERR_CORRUPT;
    sn->expires = exp;
    for (uint32_t i = 0; err == GIII_OK && i < d.toks[sh].count; i++) {
        int o = giii_json_index(&d.j, sh, i);
        giii_idx_shardref_t *r = &sn->shards[sn->nshards];
        if (!j_str(&d, o, "name", r->name, sizeof(r->name)) ||
            !j_u32(&d, o, "version", &r->version) || !j_u32(&d, o, "length", &r->length) ||
            !j_sha(&d, o, "sha256", r->sha) || r->length > file_max(GIII_IDX_TARGETS) ||
            strspn(r->name, "abcdefghijklmnopqrstuvwxyz0123456789-") != strlen(r->name)) {
            err = GIII_ERR_CORRUPT;
            break;
        }
        sn->nshards++;
    }
    int rk = giii_json_find(&d.j, 0, "revoked_keys");
    for (uint32_t i = 0; err == GIII_OK && rk >= 0 && i < d.toks[rk].count &&
                         sn->nrevoked_keys < GIII_IDX_MAX_REVOKED_KEYS;
         i++) {
        int o = giii_json_index(&d.j, rk, i);
        if (j_str(&d, o, "key", sn->revoked_keys[sn->nrevoked_keys], 49)) {
            sn->nrevoked_keys++;
        }
    }
    int mi = giii_json_find(&d.j, 0, "mirrors");
    for (uint32_t i = 0; err == GIII_OK && mi >= 0 && d.toks[mi].type == GIII_JSON_ARRAY &&
                         i < d.toks[mi].count && sn->nmirrors < GIII_IDX_MAX_MIRRORS;
         i++) {
        int t = giii_json_index(&d.j, mi, i);
        if (giii_json_str(&d.j, t, sn->mirrors[sn->nmirrors], sizeof(sn->mirrors[0])) == GIII_OK &&
            strncmp(sn->mirrors[sn->nmirrors], "https://", 8) == 0) {
            sn->nmirrors++;
        }
    }
    doc_close(&d);
    return err;
}

/* --- fetching and the local store ----------------------------------------------------------------
 */

typedef struct {
    uint8_t *buf;
    uint32_t len, cap;
} mem_sink_t;

static giii_err_t mem_sink(void *ctx, const uint8_t *data, size_t len)
{
    mem_sink_t *m = ctx;
    if ((uint64_t)m->len + len > m->cap) {
        return GIII_ERR_OVERFLOW;
    }
    memcpy(m->buf + m->len, data, len);
    m->len += (uint32_t)len;
    return GIII_OK;
}

static giii_err_t fetch(giii_index_t *x, const char *name, uint32_t max, uint32_t *len)
{
    mem_sink_t m = {.buf = x->buf, .cap = max < GIII_IDX_BUF ? max : GIII_IDX_BUF};
    giii_err_t err = x->cfg.get(x->cfg.get_ctx, name, 0, m.cap, mem_sink, &m);
    *len = m.len;
    return err;
}

static giii_err_t read_local(giii_index_t *x, const char *name, uint32_t max, uint32_t *len)
{
    char path[160];
    (void)snprintf(path, sizeof(path), "%s/%s", x->cfg.dir, name);
    const giii_fs_t *fs = x->cfg.fs;
    int fd = fs->open(fs->ctx, path, GIII_FS_READ);
    if (fd < 0) {
        return (giii_err_t)fd;
    }
    long n = fs->read(fs->ctx, fd, x->buf, max < GIII_IDX_BUF ? max : GIII_IDX_BUF);
    uint8_t extra;
    long more = n >= 0 ? fs->read(fs->ctx, fd, &extra, 1) : 0;
    (void)fs->close(fs->ctx, fd);
    if (n < 0) {
        return (giii_err_t)n;
    }
    if (more > 0) {
        return GIII_ERR_OVERFLOW;
    }
    *len = (uint32_t)n;
    return GIII_OK;
}

static giii_err_t write_local(giii_index_t *x, const char *name, const uint8_t *data, uint32_t len)
{
    char path[160], tmp[168];
    (void)snprintf(path, sizeof(path), "%s/%s", x->cfg.dir, name);
    (void)snprintf(tmp, sizeof(tmp), "%s.new", path);
    const giii_fs_t *fs = x->cfg.fs;
    int fd = fs->open(fs->ctx, tmp, GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_TRUNCATE);
    if (fd < 0) {
        return (giii_err_t)fd;
    }
    giii_err_t err = giii_fs_write_all(fs, fd, data, len);
    if (err == GIII_OK) {
        err = fs->sync(fs->ctx, fd);
    }
    (void)fs->close(fs->ctx, fd);
    if (err == GIII_OK) {
        err = fs->rename(fs->ctx, tmp, path);
    }
    if (err != GIII_OK) {
        (void)fs->unlink(fs->ctx, tmp);
    }
    return err;
}

static void shard_file(const giii_idx_shardref_t *r, char *out, size_t cap)
{
    char h[17];
    giii_hex(r->sha, 8, h);
    (void)snprintf(out, cap, "t-%s.%u.%s.gix", r->name, (unsigned)r->version, h);
}

static int64_t effective_now(giii_index_t *x)
{
    bool trusted = false;
    int64_t t = x->cfg.now != NULL ? x->cfg.now(x->cfg.now_ctx, &trusted) : 0;
    x->time_unverified = !trusted;
    if (trusted && t > x->floor_s) {
        return t;
    }
    return x->floor_s; /* unknown or older clock: never earlier than what was already seen */
}

/* Verifies a root file chained from `cur`; replaces `cur` on success. */
static giii_err_t accept_root(giii_index_t *x, giii_idx_root_t *cur, uint32_t len)
{
    giii_gix_t g;
    giii_idx_root_t next;
    giii_err_t err = giii_gix_open(x->buf, len, GIII_IDX_ROOT, &g);
    if (err == GIII_OK) {
        err = giii_idx_root_parse(&g, &next);
    }
    if (err == GIII_OK) {
        err = giii_idx_check_sigs(&g, cur, GIII_IDX_ROOT); /* the old root vouches */
    }
    if (err == GIII_OK) {
        err = giii_idx_check_sigs(&g, &next, GIII_IDX_ROOT); /* and it vouches for itself */
    }
    if (err == GIII_OK && next.version != cur->version + 1) {
        err = GIII_ERR_CORRUPT;
    }
    if (err == GIII_OK) {
        *cur = next;
    }
    return err;
}

static bool same_keys(const giii_idx_root_t *a, const giii_idx_root_t *b, int role)
{
    const giii_idx_role_t *ra = &a->roles[role], *rb = &b->roles[role];
    if (ra->nkeys != rb->nkeys || ra->threshold != rb->threshold) {
        return false;
    }
    for (uint8_t i = 0; i < ra->nkeys; i++) {
        if (memcmp(a->keys[ra->key[i]].id, b->keys[rb->key[i]].id, 16) != 0) {
            return false;
        }
    }
    return true;
}

/* timestamp + snapshot from the local store, checked against the current root. */
static void load_state(giii_index_t *x)
{
    uint32_t len = 0;
    giii_gix_t g;
    x->have_ts = x->have_snap = false;
    if (read_local(x, "timestamp.gix", file_max(GIII_IDX_TIMESTAMP), &len) != GIII_OK ||
        giii_gix_open(x->buf, len, GIII_IDX_TIMESTAMP, &g) != GIII_OK ||
        giii_idx_check_sigs(&g, &x->root, GIII_IDX_TIMESTAMP) != GIII_OK ||
        parse_timestamp(&g, &x->ts) != GIII_OK) {
        return;
    }
    x->have_ts = true;
    char name[48];
    (void)snprintf(name, sizeof(name), "snapshot.%u.gix", (unsigned)x->ts.snap_version);
    uint8_t h[32];
    if (read_local(x, name, x->ts.snap_len, &len) != GIII_OK || len != x->ts.snap_len) {
        return;
    }
    giii_sha256(x->buf, len, h);
    if (memcmp(h, x->ts.snap_sha, 32) != 0 ||
        giii_gix_open(x->buf, len, GIII_IDX_SNAPSHOT, &g) != GIII_OK ||
        giii_idx_check_sigs(&g, &x->root, GIII_IDX_SNAPSHOT) != GIII_OK ||
        parse_snapshot(&g, &x->snap) != GIII_OK || x->snap.version != x->ts.snap_version) {
        return;
    }
    x->have_snap = true;
}

giii_err_t giii_index_init(giii_index_t *x, const giii_index_config_t *cfg)
{
    memset(x, 0, sizeof(*x));
    x->cfg = *cfg;
    if (cfg->anchor == NULL || cfg->get == NULL || cfg->fs == NULL ||
        cfg->anchor_len > file_max(GIII_IDX_ROOT)) {
        return GIII_ERR_INVALID_ARG;
    }
    x->buf = malloc(GIII_IDX_BUF); /* PSRAM on the device */
    if (x->buf == NULL) {
        return GIII_ERR_NO_MEM;
    }
    (void)giii_fs_mkdirs(cfg->fs, cfg->dir);
    /* The anchor must at least be self-consistent. */
    memcpy(x->buf, cfg->anchor, cfg->anchor_len);
    giii_gix_t g;
    giii_err_t err = giii_gix_open(x->buf, cfg->anchor_len, GIII_IDX_ROOT, &g);
    if (err == GIII_OK) {
        err = giii_idx_root_parse(&g, &x->root);
    }
    if (err == GIII_OK) {
        err = giii_idx_check_sigs(&g, &x->root, GIII_IDX_ROOT);
    }
    if (err != GIII_OK) {
        giii_index_deinit(x);
        return GIII_ERR_CORRUPT;
    }
    /* Roots stored by earlier refreshes, re-verified link by link. */
    for (int i = 0; i < 64; i++) {
        char name[32];
        uint32_t len = 0;
        (void)snprintf(name, sizeof(name), "root.%u.gix", (unsigned)x->root.version + 1);
        if (read_local(x, name, file_max(GIII_IDX_ROOT), &len) != GIII_OK ||
            accept_root(x, &x->root, len) != GIII_OK) {
            break;
        }
    }
    x->floor_s = cfg->build_epoch;
    uint32_t len = 0;
    if (read_local(x, "floor", 8, &len) == GIII_OK && len == 8) {
        int64_t f = 0;
        for (int i = 7; i >= 0; i--) {
            f = (f << 8) | x->buf[i];
        }
        if (f > x->floor_s) {
            x->floor_s = f;
        }
    }
    load_state(x);
    return GIII_OK;
}

void giii_index_deinit(giii_index_t *x)
{
    free(x->buf);
    x->buf = NULL;
}

bool giii_index_fresh(giii_index_t *x)
{
    int64_t now = effective_now(x);
    return x->have_ts && x->have_snap && x->root.expires >= now && x->ts.expires >= now &&
           x->snap.expires >= now;
}

/* --- refresh
 * --------------------------------------------------------------------------------------- */

static giii_err_t verify_shard(giii_index_t *x, const giii_idx_root_t *root,
                               const giii_idx_shardref_t *r, uint32_t len, int64_t now)
{
    uint8_t h[32];
    giii_sha256(x->buf, len, h);
    if (len != r->length || memcmp(h, r->sha, 32) != 0) {
        return fail(x, GIII_ERR_CORRUPT, "shard %s does not match the snapshot", r->name);
    }
    giii_gix_t g;
    giii_err_t err = giii_gix_open(x->buf, len, GIII_IDX_TARGETS, &g);
    if (err == GIII_OK) {
        err = giii_idx_check_sigs(&g, root, GIII_IDX_TARGETS);
    }
    doc_t d;
    if (err == GIII_OK) {
        err = doc_open(&d, &g, "targets");
    }
    if (err != GIII_OK) {
        return fail(x, GIII_ERR_CORRUPT, "shard %s: bad signature or format", r->name);
    }
    char name[24] = "";
    uint32_t v = 0, exp = 0;
    bool ok = j_str(&d, 0, "name", name, sizeof(name)) && strcmp(name, r->name) == 0 &&
              j_u32(&d, 0, "version", &v) && v == r->version && j_u32(&d, 0, "expires", &exp);
    doc_close(&d);
    if (!ok) {
        return fail(x, GIII_ERR_CORRUPT, "shard %s: name or version mismatch", r->name);
    }
    if ((int64_t)exp < now) {
        return fail(x, GIII_ERR_STATE, "shard %s expired", r->name);
    }
    return GIII_OK;
}

giii_err_t giii_index_refresh(giii_index_t *x)
{
    x->refreshes++;
    x->why[0] = '\0';
    giii_idx_root_t root = x->root;
    bool have_ts = x->have_ts, have_snap = x->have_snap;
    uint32_t len = 0;
    uint32_t first_new_root = root.version + 1;
    giii_err_t err;

    /* 1. root chain: each new root is stored as soon as it verified (it is part of the chain). */
    for (int i = 0; i < ROOT_CHAIN_MAX; i++) {
        char name[32];
        (void)snprintf(name, sizeof(name), "root/%u.gix", (unsigned)root.version + 1);
        err = fetch(x, name, file_max(GIII_IDX_ROOT), &len);
        if (err == GIII_ERR_NOT_FOUND) {
            break;
        }
        if (err != GIII_OK) {
            x->rejected++;
            return fail(x, err, "cannot fetch %s", name);
        }
        giii_idx_root_t prev = root;
        err = accept_root(x, &root, len);
        if (err != GIII_OK) {
            x->rejected++;
            return fail(x, err == GIII_ERR_DENIED ? GIII_ERR_DENIED : GIII_ERR_CORRUPT,
                        "%s is not signed by the trusted root", name);
        }
        (void)snprintf(name, sizeof(name), "root.%u.gix", (unsigned)root.version);
        (void)write_local(x, name, x->buf, len);
        if (!same_keys(&prev, &root, GIII_IDX_TIMESTAMP) ||
            !same_keys(&prev, &root, GIII_IDX_SNAPSHOT)) {
            have_ts = have_snap = false; /* keys replaced: forget pins (fast-forward recovery) */
        }
    }
    if (root.version >= first_new_root) {
        x->root = root;
        if (!have_ts) {
            x->have_ts = x->have_snap = false;
        }
    }
    int64_t now = effective_now(x);
    if (root.expires < now) {
        x->rejected++;
        return fail(x, GIII_ERR_STATE, "root metadata expired%s",
                    x->time_unverified ? " (clock not set)" : "");
    }

    /* 2. timestamp */
    err = fetch(x, "timestamp.gix", file_max(GIII_IDX_TIMESTAMP), &len);
    if (err != GIII_OK) {
        x->rejected++;
        return fail(x, err, "cannot fetch the timestamp%s", "");
    }
    giii_gix_t g;
    giii_idx_timestamp_t ts;
    err = giii_gix_open(x->buf, len, GIII_IDX_TIMESTAMP, &g);
    if (err == GIII_OK) {
        err = giii_idx_check_sigs(&g, &root, GIII_IDX_TIMESTAMP);
    }
    if (err == GIII_OK) {
        err = parse_timestamp(&g, &ts);
    }
    if (err != GIII_OK) {
        x->rejected++;
        return fail(x, err == GIII_ERR_OVERFLOW ? err : GIII_ERR_CORRUPT,
                    "timestamp: bad signature, key or format%s", "");
    }
    if (have_ts && ts.version < x->ts.version) {
        x->rejected++;
        return fail(x, GIII_ERR_DENIED, "timestamp rollback%s", "");
    }
    if (ts.expires < now) {
        x->rejected++;
        return fail(x, GIII_ERR_STATE, "timestamp expired%s",
                    x->time_unverified ? " (clock not set)" : "");
    }
    uint8_t *ts_blob = malloc(len);
    uint32_t ts_len = len;
    if (ts_blob == NULL) {
        return GIII_ERR_NO_MEM;
    }
    memcpy(ts_blob, x->buf, len);

    /* 3. snapshot */
    giii_idx_snapshot_t *snap = malloc(sizeof(*snap));
    uint8_t *snap_blob = NULL;
    uint32_t snap_len = 0;
    bool new_snap = !have_snap || x->snap.version != ts.snap_version ||
                    memcmp(x->ts.snap_sha, ts.snap_sha, 32) != 0;
    err = snap != NULL ? GIII_OK : GIII_ERR_NO_MEM;
    if (err == GIII_OK && !new_snap) {
        *snap = x->snap;
    } else if (err == GIII_OK) {
        char name[48];
        (void)snprintf(name, sizeof(name), "snapshot/%u.gix", (unsigned)ts.snap_version);
        err = fetch(x, name, ts.snap_len, &len);
        uint8_t h[32];
        giii_sha256(x->buf, len, h);
        if (err == GIII_OK && (len != ts.snap_len || memcmp(h, ts.snap_sha, 32) != 0)) {
            err = fail(x, GIII_ERR_CORRUPT, "snapshot does not match the timestamp%s", "");
        } else if (err != GIII_OK) {
            (void)fail(x, err, "cannot fetch the snapshot%s", "");
        }
        if (err == GIII_OK) {
            err = giii_gix_open(x->buf, len, GIII_IDX_SNAPSHOT, &g);
            if (err == GIII_OK) {
                err = giii_idx_check_sigs(&g, &root, GIII_IDX_SNAPSHOT);
            }
            if (err == GIII_OK) {
                err = parse_snapshot(&g, snap);
            }
            if (err != GIII_OK || snap->version != ts.snap_version) {
                err = fail(x, GIII_ERR_CORRUPT, "snapshot: bad signature, key or version%s", "");
            }
        }
        if (err == GIII_OK && have_snap && snap->version < x->snap.version) {
            err = fail(x, GIII_ERR_DENIED, "snapshot rollback%s", "");
        }
        for (uint8_t i = 0; err == GIII_OK && have_snap && i < snap->nshards; i++) {
            for (uint8_t k = 0; k < x->snap.nshards; k++) {
                if (strcmp(snap->shards[i].name, x->snap.shards[k].name) == 0 &&
                    snap->shards[i].version < x->snap.shards[k].version) {
                    err = fail(x, GIII_ERR_DENIED, "shard %s rollback", snap->shards[i].name);
                }
            }
        }
        if (err == GIII_OK) {
            snap_len = len;
            snap_blob = malloc(len);
            err = snap_blob != NULL ? GIII_OK : GIII_ERR_NO_MEM;
            if (snap_blob != NULL) {
                memcpy(snap_blob, x->buf, len);
            }
        }
    }
    if (err == GIII_OK && snap->expires < now) {
        err = fail(x, GIII_ERR_STATE, "snapshot expired%s", "");
    }

    /* 4. shards that changed, each written under its own name (old ones stay valid) */
    for (uint8_t i = 0; err == GIII_OK && i < snap->nshards; i++) {
        const giii_idx_shardref_t *r = &snap->shards[i];
        char local[64];
        shard_file(r, local, sizeof(local));
        if (read_local(x, local, r->length, &len) == GIII_OK) {
            err = verify_shard(x, &root, r, len, now);
            if (err == GIII_OK) {
                continue; /* already have exactly this one */
            }
            if (err == GIII_ERR_STATE) {
                break; /* expired: a fresh copy would carry the same version */
            }
        }
        char name[64];
        (void)snprintf(name, sizeof(name), "targets/%s.%u.gix", r->name, (unsigned)r->version);
        err = fetch(x, name, r->length, &len);
        if (err != GIII_OK) {
            (void)fail(x, err, "cannot fetch shard %s", r->name);
            break;
        }
        err = verify_shard(x, &root, r, len, now);
        if (err == GIII_OK) {
            err = write_local(x, local, x->buf, len);
        }
    }

    /* 5. commit: snapshot file, then the timestamp (the commit point), then the time floor */
    if (err == GIII_OK && snap_blob != NULL) {
        char name[48];
        (void)snprintf(name, sizeof(name), "snapshot.%u.gix", (unsigned)snap->version);
        err = write_local(x, name, snap_blob, snap_len);
    }
    if (err == GIII_OK) {
        err = write_local(x, "timestamp.gix", ts_blob, ts_len);
    }
    if (err == GIII_OK) {
        uint32_t old_snap_version = x->have_snap ? x->snap.version : 0;
        x->ts = ts;
        x->snap = *snap;
        x->have_ts = x->have_snap = true;
        if (!x->time_unverified && now > x->floor_s) {
            x->floor_s = now;
            uint8_t f[8];
            for (int i = 0; i < 8; i++) {
                f[i] = (uint8_t)((uint64_t)now >> (8 * i));
            }
            (void)write_local(x, "floor", f, 8);
        }
        if (old_snap_version != 0 && old_snap_version != x->snap.version) {
            char name[160];
            (void)snprintf(name, sizeof(name), "%s/snapshot.%u.gix", x->cfg.dir,
                           (unsigned)old_snap_version);
            (void)x->cfg.fs->unlink(x->cfg.fs->ctx, name);
        }
    } else {
        x->rejected++;
    }
    free(ts_blob);
    free(snap_blob);
    free(snap);
    return err;
}

/* --- catalog
 * ---------------------------------------------------------------------------------------- */

static int semver_cmp(const char *a, const char *b)
{
    giii_semver_t va, vb;
    if (giii_semver_parse(a, &va) != GIII_OK || giii_semver_parse(b, &vb) != GIII_OK) {
        return strcmp(a, b);
    }
    return giii_semver_cmp(&va, &vb);
}

static uint8_t type_of(const char *t)
{
    for (int i = 0; i < GIII_PKG_TYPE_COUNT; i++) {
        if (strcmp(t, giii_pkg_type_name((giii_pkg_type_t)i)) == 0) {
            return (uint8_t)i;
        }
    }
    return 0xFF;
}

bool giii_index_key_revoked(const giii_index_t *x, const char *key)
{
    for (uint8_t i = 0; i < x->snap.nrevoked_keys; i++) {
        if (strcmp(x->snap.revoked_keys[i], key) == 0) {
            return true;
        }
    }
    return false;
}

typedef bool (*entry_fn)(void *ctx, const giii_idx_entry_t *e); /* false: stop */

static bool fill_entry(const doc_t *d, int o, giii_idx_entry_t *e)
{
    memset(e, 0, sizeof(*e));
    char type[16];
    if (!j_str(d, o, "id", e->id, sizeof(e->id)) || !j_str(d, o, "type", type, sizeof(type)) ||
        !j_str(d, o, "version", e->version, sizeof(e->version)) ||
        !j_str(d, o, "key", e->key, sizeof(e->key)) ||
        !j_str(d, o, "path", e->path, sizeof(e->path)) || !j_sha(d, o, "sha256", e->sha) ||
        !j_u32(d, o, "length", &e->length) || strncmp(e->path, "blobs/", 6) != 0 ||
        strstr(e->path, "..") != NULL) {
        return false;
    }
    e->type = type_of(type);
    if (e->type == 0xFF) {
        return false;
    }
    (void)j_str(d, o, "publisher", e->publisher, sizeof(e->publisher));
    (void)j_str(d, o, "name", e->name, sizeof(e->name));
    (void)j_str(d, o, "summary", e->summary, sizeof(e->summary));
    (void)j_str(d, o, "runtime", e->runtime, sizeof(e->runtime));
    (void)j_str(d, o, "sdk_min", e->sdk_min, sizeof(e->sdk_min));
    e->has_icon = j_sha(d, o, "icon", e->icon_sha);
    int rv = giii_json_find(&d->j, o, "reviewed");
    if (rv >= 0) {
        (void)giii_json_bool(&d->j, rv, &e->reviewed);
    }
    int deps = giii_json_find(&d->j, o, "deps");
    for (uint32_t i = 0; deps >= 0 && i < d->toks[deps].count && e->ndeps < GIII_IDX_MAX_DEPS;
         i++) {
        int dd = giii_json_index(&d->j, deps, i);
        giii_idx_dep_t *dep = &e->deps[e->ndeps];
        if (j_str(d, dd, "id", dep->id, sizeof(dep->id)) &&
            j_str(d, dd, "min", dep->min, sizeof(dep->min))) {
            (void)j_str(d, dd, "below", dep->below, sizeof(dep->below));
            e->ndeps++;
        }
    }
    return true;
}

/* Calls fn for every entry of every verified shard (type filter applied by the caller). */
static giii_err_t walk(giii_index_t *x, entry_fn fn, void *ctx)
{
    if (!x->have_snap) {
        return GIII_ERR_UNAVAILABLE;
    }
    /* Browsing works offline: expiry is not enforced here, installs check it. */
    giii_idx_entry_t *e = malloc(sizeof(*e));
    if (e == NULL) {
        return GIII_ERR_NO_MEM;
    }
    bool go = true;
    for (uint8_t s = 0; go && s < x->snap.nshards; s++) {
        const giii_idx_shardref_t *r = &x->snap.shards[s];
        char local[64];
        uint32_t len = 0;
        shard_file(r, local, sizeof(local));
        uint8_t h[32];
        if (read_local(x, local, r->length, &len) != GIII_OK || len != r->length) {
            continue; /* missing or torn: skipped until the next refresh */
        }
        giii_sha256(x->buf, len, h);
        giii_gix_t g;
        doc_t d;
        if (memcmp(h, r->sha, 32) != 0 ||
            giii_gix_open(x->buf, len, GIII_IDX_TARGETS, &g) != GIII_OK ||
            doc_open(&d, &g, "targets") != GIII_OK) {
            continue;
        }
        int pk = giii_json_find(&d.j, 0, "packages");
        int rv = giii_json_find(&d.j, 0, "revoked");
        for (uint32_t i = 0; go && pk >= 0 && i < d.toks[pk].count; i++) {
            if (!fill_entry(&d, giii_json_index(&d.j, pk, i), e)) {
                continue;
            }
            for (uint32_t k = 0; rv >= 0 && k < d.toks[rv].count; k++) {
                int ro = giii_json_index(&d.j, rv, k);
                char id[65], ver[32];
                if (j_str(&d, ro, "id", id, sizeof(id)) &&
                    j_str(&d, ro, "version", ver, sizeof(ver)) && strcmp(id, e->id) == 0 &&
                    (strcmp(ver, e->version) == 0 || strcmp(ver, "*") == 0)) {
                    e->revoked = true;
                    (void)j_str(&d, ro, "reason", e->revoke_reason, sizeof(e->revoke_reason));
                }
            }
            if (giii_index_key_revoked(x, e->key)) {
                e->revoked = true;
                (void)snprintf(e->revoke_reason, sizeof(e->revoke_reason),
                               "the publisher's key was revoked");
            }
            go = fn(ctx, e);
        }
        doc_close(&d);
    }
    free(e);
    return GIII_OK;
}

typedef struct {
    int type;
    uint32_t from, seen;
    giii_idx_entry_t *out;
    uint32_t max, count;
    bool more;
} list_ctx_t;

static bool list_fn(void *ctx, const giii_idx_entry_t *e)
{
    list_ctx_t *c = ctx;
    if (c->type >= 0 && e->type != c->type) {
        return true;
    }
    if (c->seen++ < c->from) {
        return true;
    }
    if (c->count == c->max) {
        c->more = true;
        return false;
    }
    c->out[c->count++] = *e;
    return true;
}

giii_err_t giii_index_list(giii_index_t *x, int type, uint32_t from, giii_idx_entry_t *out,
                           uint32_t max, uint32_t *count, uint32_t *next)
{
    list_ctx_t c = {.type = type, .from = from, .out = out, .max = max};
    giii_err_t err = walk(x, list_fn, &c);
    *count = c.count;
    *next = c.more ? from + c.count : UINT32_MAX;
    return err;
}

typedef struct {
    const char *id;
    const char *version;
    const char *min, *below; /* optional range */
    giii_idx_entry_t *out;
    bool found;
} find_ctx_t;

static bool find_fn(void *ctx, const giii_idx_entry_t *e)
{
    find_ctx_t *c = ctx;
    if (strcmp(e->id, c->id) != 0) {
        return true;
    }
    if (c->version != NULL) {
        if (strcmp(e->version, c->version) == 0) {
            *c->out = *e;
            c->found = true;
            return false;
        }
        return true;
    }
    if (e->revoked || (c->min != NULL && semver_cmp(e->version, c->min) < 0) ||
        (c->below != NULL && c->below[0] && semver_cmp(e->version, c->below) >= 0)) {
        return true;
    }
    if (!c->found || semver_cmp(e->version, c->out->version) > 0) {
        *c->out = *e;
        c->found = true;
    }
    return true;
}

giii_err_t giii_index_find(giii_index_t *x, const char *id, const char *version,
                           giii_idx_entry_t *out)
{
    find_ctx_t c = {.id = id, .version = version, .out = out};
    giii_err_t err = walk(x, find_fn, &c);
    if (err != GIII_OK) {
        return err;
    }
    return c.found ? GIII_OK : GIII_ERR_NOT_FOUND;
}

static bool satisfies(const char *v, const giii_idx_dep_t *d)
{
    return semver_cmp(v, d->min) >= 0 && (d->below[0] == '\0' || semver_cmp(v, d->below) < 0);
}

static giii_err_t plan_add(giii_index_t *x, giii_pkgmgr_t *pm, const giii_idx_entry_t *e,
                           giii_idx_plan_t *plan, int depth)
{
    if (depth > 3) {
        return fail(x, GIII_ERR_OVERFLOW, "dependency chain of %s is too deep", e->id);
    }
    for (uint8_t i = 0; i < e->ndeps; i++) {
        const giii_idx_dep_t *d = &e->deps[i];
        const giii_pkgrec_t *rec = giii_pkgmgr_find(pm, d->id);
        if (rec != NULL && satisfies(rec->version, d)) {
            continue;
        }
        bool planned = false;
        for (uint8_t k = 0; k < plan->n; k++) {
            planned = planned || strcmp(plan->items[k].id, d->id) == 0;
        }
        if (planned) {
            continue;
        }
        giii_idx_entry_t *dep = malloc(sizeof(*dep));
        if (dep == NULL) {
            return GIII_ERR_NO_MEM;
        }
        find_ctx_t c = {.id = d->id, .min = d->min, .below = d->below, .out = dep};
        giii_err_t err = walk(x, find_fn, &c);
        if (err == GIII_OK && !c.found) {
            err = fail(x, GIII_ERR_NOT_FOUND, "dependency %s is not in the official index", d->id);
        }
        if (err == GIII_OK) {
            err = plan_add(x, pm, dep, plan, depth + 1);
        }
        free(dep);
        if (err != GIII_OK) {
            return err;
        }
    }
    if (plan->n >= sizeof(plan->items) / sizeof(plan->items[0])) {
        return fail(x, GIII_ERR_OVERFLOW, "too many dependencies for %s", e->id);
    }
    plan->items[plan->n++] = *e;
    return GIII_OK;
}

giii_err_t giii_index_plan(giii_index_t *x, giii_pkgmgr_t *pm, const char *id,
                           giii_idx_plan_t *plan)
{
    memset(plan, 0, sizeof(*plan));
    giii_idx_entry_t *e = malloc(sizeof(*e));
    if (e == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_err_t err = giii_index_find(x, id, NULL, e);
    if (err == GIII_ERR_NOT_FOUND) {
        err = fail(x, err, "%s is not in the official index (USB can still install it)", id);
    }
    if (err == GIII_OK) {
        err = plan_add(x, pm, e, plan, 0);
    }
    free(e);
    return err;
}

/* --- downloads
 * ------------------------------------------------------------------------------------- */

typedef struct {
    const giii_fs_t *fs;
    int fd;
    giii_sha256_t sha;
    uint32_t done, total;
    const giii_idx_download_opts_t *opts;
} dl_t;

static giii_err_t dl_sink(void *ctx, const uint8_t *data, size_t len)
{
    dl_t *d = ctx;
    if (d->opts != NULL && d->opts->cancel != NULL && *d->opts->cancel) {
        return GIII_ERR_CANCELLED;
    }
    if ((uint64_t)d->done + len > d->total) {
        return GIII_ERR_OVERFLOW;
    }
    giii_err_t err = giii_fs_write_all(d->fs, d->fd, data, len);
    if (err != GIII_OK) {
        return err;
    }
    giii_sha256_update(&d->sha, data, len);
    d->done += (uint32_t)len;
    if (d->opts != NULL && d->opts->progress != NULL) {
        d->opts->progress(d->opts->ctx, d->done, d->total);
    }
    return GIII_OK;
}

giii_err_t giii_index_download(giii_index_t *x, const giii_idx_entry_t *e, const giii_fs_t *fs,
                               const char *dst, const giii_idx_download_opts_t *opts)
{
    char part[176];
    (void)snprintf(part, sizeof(part), "%s.part", dst);
    uint8_t tries = opts != NULL && opts->retries ? opts->retries : 3;
    giii_err_t err = GIII_ERR_IO;
    for (uint8_t attempt = 0; attempt <= tries; attempt++) {
        dl_t d = {.fs = fs, .total = e->length, .opts = opts};
        giii_sha256_init(&d.sha);
        giii_fs_stat_t st = {0};
        if (fs->stat(fs->ctx, part, &st) == GIII_OK && st.size > e->length) {
            (void)fs->unlink(fs->ctx, part);
            st.size = 0;
        }
        /* resume: re-hash what is already on disk */
        int in = st.size > 0 ? fs->open(fs->ctx, part, GIII_FS_READ) : -1;
        while (in >= 0 && d.done < st.size) {
            long n = fs->read(fs->ctx, in, x->buf, GIII_IDX_BUF);
            if (n <= 0) {
                break;
            }
            giii_sha256_update(&d.sha, x->buf, (size_t)n);
            d.done += (uint32_t)n;
        }
        if (in >= 0) {
            (void)fs->close(fs->ctx, in);
        }
        d.fd = fs->open(fs->ctx, part, GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_APPEND);
        if (d.fd < 0) {
            return (giii_err_t)d.fd;
        }
        err = d.done < d.total
                  ? x->cfg.get(x->cfg.get_ctx, e->path, d.done, d.total - d.done, dl_sink, &d)
                  : GIII_OK;
        (void)fs->sync(fs->ctx, d.fd);
        (void)fs->close(fs->ctx, d.fd);
        if (err == GIII_OK && d.done == d.total) {
            uint8_t h[32];
            giii_sha256_final(&d.sha, h);
            if (memcmp(h, e->sha, 32) != 0) {
                (void)fs->unlink(fs->ctx, part);
                return fail(x, GIII_ERR_CORRUPT, "%s: archive does not match the index", e->id);
            }
            (void)fs->unlink(fs->ctx, dst);
            return fs->rename(fs->ctx, part, dst);
        }
        if (err == GIII_OK) {
            err = GIII_ERR_IO; /* short read: try again from where it stopped */
        }
        if (err == GIII_ERR_CANCELLED || err == GIII_ERR_OVERFLOW || err == GIII_ERR_NO_SPACE) {
            if (err != GIII_ERR_CANCELLED) {
                (void)fs->unlink(fs->ctx, part);
            }
            break; /* a cancelled download can be resumed later */
        }
    }
    return fail(x, err, "download of %s failed", e->id);
}

giii_err_t giii_index_install(giii_index_t *x, giii_pkgmgr_t *pm, const giii_idx_entry_t *e,
                              const char *archive, bool replace, giii_install_result_t *res)
{
    memset(res, 0, sizeof(*res));
    if (!giii_index_fresh(x)) {
        return fail(x, GIII_ERR_STATE, "the index is out of date: refresh it first%s", "");
    }
    if (e->revoked || giii_index_key_revoked(x, e->key)) {
        return fail(x, GIII_ERR_DENIED, "%s is revoked", e->id);
    }
    giii_install_opts_t opts = {.origin = GIII_ORIGIN_OFFICIAL,
                                .expected_sha256 = e->sha,
                                .allow_publisher_change = replace};
    giii_err_t err = giii_pkgmgr_install(pm, archive, &opts, res);
    if (err != GIII_OK) {
        (void)snprintf(x->why, sizeof(x->why), "%s", res->why);
    }
    return err;
}

giii_err_t giii_index_update_for(giii_index_t *x, giii_pkgmgr_t *pm, const char *id,
                                 giii_idx_entry_t *out)
{
    memset(out, 0, sizeof(*out));
    const giii_pkgrec_t *rec = giii_pkgmgr_find(pm, id);
    if (rec == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    giii_idx_entry_t *e = malloc(sizeof(*e));
    if (e == NULL) {
        return GIII_ERR_NO_MEM;
    }
    giii_err_t err = giii_index_find(x, id, NULL, e);
    if (err == GIII_OK && semver_cmp(e->version, rec->version) > 0) {
        *out = *e;
    }
    free(e);
    return err == GIII_ERR_NOT_FOUND ? GIII_OK : err;
}
