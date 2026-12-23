#include "giii/json.h"

#include <string.h>

typedef struct {
    giii_json_t *j;
    size_t pos;
    uint16_t depth;
} parser_t;

static giii_err_t fail(parser_t *p)
{
    p->j->error_at = p->pos;
    return GIII_ERR_CORRUPT;
}

static void skip_ws(parser_t *p)
{
    while (p->pos < p->j->len) {
        char c = p->j->text[p->pos];
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r') {
            break;
        }
        p->pos++;
    }
}

static int new_tok(parser_t *p, uint8_t type, uint32_t start)
{
    if (p->j->ntoks >= p->j->cap) {
        return -1;
    }
    giii_json_tok_t *t = &p->j->toks[p->j->ntoks];
    memset(t, 0, sizeof(*t));
    t->type = type;
    t->start = start;
    return (int)p->j->ntoks++;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

static bool read_u4(const char *s, size_t len, size_t at, uint32_t *out)
{
    if (at + 4 > len) {
        return false;
    }
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hexval(s[at + (size_t)i]);
        if (h < 0) {
            return false;
        }
        v = (v << 4) | (uint32_t)h;
    }
    *out = v;
    return true;
}

/* Length of a valid UTF-8 sequence starting at s[i], or 0. Rejects overlongs/surrogates. */
static size_t utf8_len(const unsigned char *s, size_t len, size_t i)
{
    unsigned char c = s[i];
    size_t n;
    uint32_t cp;
    if (c < 0x80) {
        return 1;
    } else if ((c & 0xe0) == 0xc0) {
        n = 2;
        cp = c & 0x1f;
    } else if ((c & 0xf0) == 0xe0) {
        n = 3;
        cp = c & 0x0f;
    } else if ((c & 0xf8) == 0xf0) {
        n = 4;
        cp = c & 0x07;
    } else {
        return 0;
    }
    if (i + n > len) {
        return 0;
    }
    for (size_t k = 1; k < n; k++) {
        if ((s[i + k] & 0xc0) != 0x80) {
            return 0;
        }
        cp = (cp << 6) | (s[i + k] & 0x3f);
    }
    static const uint32_t min[5] = {0, 0, 0x80, 0x800, 0x10000};
    if (cp < min[n] || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) {
        return 0;
    }
    return n;
}

static giii_err_t parse_string(parser_t *p, int *out)
{
    const char *s = p->j->text;
    size_t len = p->j->len;
    p->pos++; /* opening quote */
    int t = new_tok(p, GIII_JSON_STRING, (uint32_t)p->pos);
    if (t < 0) {
        return GIII_ERR_OVERFLOW;
    }
    while (p->pos < len) {
        unsigned char c = (unsigned char)s[p->pos];
        if (c == '"') {
            p->j->toks[t].end = (uint32_t)p->pos;
            p->pos++;
            p->j->toks[t].next = p->j->ntoks;
            *out = t;
            return GIII_OK;
        }
        if (c < 0x20) {
            return fail(p);
        }
        if (c == '\\') {
            if (p->pos + 1 >= len) {
                return fail(p);
            }
            char e = s[p->pos + 1];
            if (strchr("\"\\/bfnrt", e) != NULL && e != '\0') {
                p->pos += 2;
                continue;
            }
            if (e != 'u') {
                return fail(p);
            }
            uint32_t u;
            if (!read_u4(s, len, p->pos + 2, &u)) {
                return fail(p);
            }
            p->pos += 6;
            if (u >= 0xdc00 && u <= 0xdfff) {
                return fail(p); /* lone low surrogate */
            }
            if (u >= 0xd800 && u <= 0xdbff) {
                uint32_t lo;
                if (p->pos + 1 >= len || s[p->pos] != '\\' || s[p->pos + 1] != 'u' ||
                    !read_u4(s, len, p->pos + 2, &lo) || lo < 0xdc00 || lo > 0xdfff) {
                    return fail(p);
                }
                p->pos += 6;
            }
            continue;
        }
        size_t n = utf8_len((const unsigned char *)s, len, p->pos);
        if (n == 0) {
            return fail(p);
        }
        p->pos += n;
    }
    return fail(p);
}

static giii_err_t parse_number(parser_t *p, int *out)
{
    const char *s = p->j->text;
    size_t len = p->j->len;
    size_t start = p->pos;
    if (s[p->pos] == '-') {
        p->pos++;
    }
    if (p->pos >= len) {
        return fail(p);
    }
    if (s[p->pos] == '0') {
        p->pos++;
    } else if (s[p->pos] >= '1' && s[p->pos] <= '9') {
        while (p->pos < len && s[p->pos] >= '0' && s[p->pos] <= '9') {
            p->pos++;
        }
    } else {
        return fail(p);
    }
    if (p->pos < len && s[p->pos] == '.') {
        p->pos++;
        size_t digits = p->pos;
        while (p->pos < len && s[p->pos] >= '0' && s[p->pos] <= '9') {
            p->pos++;
        }
        if (p->pos == digits) {
            return fail(p);
        }
    }
    if (p->pos < len && (s[p->pos] == 'e' || s[p->pos] == 'E')) {
        p->pos++;
        if (p->pos < len && (s[p->pos] == '+' || s[p->pos] == '-')) {
            p->pos++;
        }
        size_t digits = p->pos;
        while (p->pos < len && s[p->pos] >= '0' && s[p->pos] <= '9') {
            p->pos++;
        }
        if (p->pos == digits) {
            return fail(p);
        }
    }
    int t = new_tok(p, GIII_JSON_NUMBER, (uint32_t)start);
    if (t < 0) {
        return GIII_ERR_OVERFLOW;
    }
    p->j->toks[t].end = (uint32_t)p->pos;
    p->j->toks[t].next = p->j->ntoks;
    *out = t;
    return GIII_OK;
}

static giii_err_t parse_value(parser_t *p, int *out);

/* The raw bytes of a string token when it holds no escape (they are then its value). */
static bool plain(const giii_json_t *j, int t, const char **s, uint32_t *n)
{
    const giii_json_tok_t *k = &j->toks[t];
    *s = j->text + k->start;
    *n = k->end - k->start;
    return k->type == GIII_JSON_STRING && memchr(*s, '\\', *n) == NULL;
}

static bool same_key(const giii_json_t *j, int a, int b)
{
    const char *ra, *rb;
    uint32_t na, nb;
    if (plain(j, a, &ra, &na) && plain(j, b, &rb, &nb)) {
        return na == nb && memcmp(ra, rb, na) == 0; /* the common case: no unescaping */
    }
    /* Raw comparison; keys with escapes are compared after unescaping. */
    char x[128], y[128];
    if (giii_json_str(j, a, x, sizeof(x)) != GIII_OK ||
        giii_json_str(j, b, y, sizeof(y)) != GIII_OK) {
        uint32_t la = j->toks[a].end - j->toks[a].start;
        uint32_t lb = j->toks[b].end - j->toks[b].start;
        return la == lb && memcmp(j->text + j->toks[a].start, j->text + j->toks[b].start, la) == 0;
    }
    return strcmp(x, y) == 0;
}

static giii_err_t parse_container(parser_t *p, bool object, int *out)
{
    if (++p->depth > p->j->max_depth) {
        return fail(p);
    }
    int t = new_tok(p, object ? GIII_JSON_OBJECT : GIII_JSON_ARRAY, (uint32_t)p->pos);
    if (t < 0) {
        return GIII_ERR_OVERFLOW;
    }
    p->pos++;
    skip_ws(p);
    char close = object ? '}' : ']';
    uint32_t count = 0;
    int keys[64];
    if (p->pos < p->j->len && p->j->text[p->pos] == close) {
        p->pos++;
    } else {
        for (;;) {
            skip_ws(p);
            if (object) {
                if (p->pos >= p->j->len || p->j->text[p->pos] != '"') {
                    return fail(p);
                }
                int k;
                giii_err_t err = parse_string(p, &k);
                if (err != GIII_OK) {
                    return err;
                }
                for (uint32_t i = 0; i < count && i < 64; i++) {
                    if (same_key(p->j, keys[i], k)) {
                        return fail(p); /* duplicate key */
                    }
                }
                if (count >= 64) {
                    return fail(p); /* objects are small in every GiiiCon format */
                }
                keys[count] = k;
                skip_ws(p);
                if (p->pos >= p->j->len || p->j->text[p->pos] != ':') {
                    return fail(p);
                }
                p->pos++;
                skip_ws(p);
            }
            int v;
            giii_err_t err = parse_value(p, &v);
            if (err != GIII_OK) {
                return err;
            }
            count++;
            skip_ws(p);
            if (p->pos >= p->j->len) {
                return fail(p);
            }
            char c = p->j->text[p->pos++];
            if (c == close) {
                break;
            }
            if (c != ',') {
                p->pos--;
                return fail(p);
            }
        }
    }
    p->depth--;
    p->j->toks[t].end = (uint32_t)p->pos;
    p->j->toks[t].count = count;
    p->j->toks[t].next = p->j->ntoks;
    *out = t;
    return GIII_OK;
}

static giii_err_t literal(parser_t *p, const char *word, uint8_t type, int *out)
{
    size_t n = strlen(word);
    if (p->pos + n > p->j->len || memcmp(p->j->text + p->pos, word, n) != 0) {
        return fail(p);
    }
    int t = new_tok(p, type, (uint32_t)p->pos);
    if (t < 0) {
        return GIII_ERR_OVERFLOW;
    }
    p->pos += n;
    p->j->toks[t].end = (uint32_t)p->pos;
    p->j->toks[t].next = p->j->ntoks;
    *out = t;
    return GIII_OK;
}

static giii_err_t parse_value(parser_t *p, int *out)
{
    skip_ws(p);
    if (p->pos >= p->j->len) {
        return fail(p);
    }
    char c = p->j->text[p->pos];
    switch (c) {
    case '{':
        return parse_container(p, true, out);
    case '[':
        return parse_container(p, false, out);
    case '"':
        return parse_string(p, out);
    case 't':
        return literal(p, "true", GIII_JSON_TRUE, out);
    case 'f':
        return literal(p, "false", GIII_JSON_FALSE, out);
    case 'n':
        return literal(p, "null", GIII_JSON_NULL, out);
    default:
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parse_number(p, out);
        }
        return fail(p);
    }
}

giii_err_t giii_json_parse(giii_json_t *j, const char *text, size_t len, giii_json_tok_t *toks,
                           uint32_t cap, uint16_t max_depth)
{
    memset(j, 0, sizeof(*j));
    j->text = text;
    j->len = len;
    j->toks = toks;
    j->cap = cap;
    j->max_depth = max_depth ? max_depth : 16;
    if (text == NULL || toks == NULL || cap == 0 || len > 0xffffff00u) {
        return GIII_ERR_INVALID_ARG;
    }
    parser_t p = {.j = j};
    int root;
    giii_err_t err = parse_value(&p, &root);
    if (err != GIII_OK) {
        return err;
    }
    skip_ws(&p);
    if (p.pos != len) {
        return fail(&p); /* trailing data */
    }
    return GIII_OK;
}

int giii_json_find(const giii_json_t *j, int obj, const char *key)
{
    if (obj < 0 || (uint32_t)obj >= j->ntoks || j->toks[obj].type != GIII_JSON_OBJECT) {
        return -1;
    }
    uint32_t t = (uint32_t)obj + 1;
    for (uint32_t i = 0; i < j->toks[obj].count; i++) {
        uint32_t v = t + 1;
        if (giii_json_eq(j, (int)t, key)) {
            return (int)v;
        }
        t = j->toks[v].next;
    }
    return -1;
}

int giii_json_index(const giii_json_t *j, int arr, uint32_t i)
{
    if (arr < 0 || (uint32_t)arr >= j->ntoks || j->toks[arr].type != GIII_JSON_ARRAY ||
        i >= j->toks[arr].count) {
        return -1;
    }
    uint32_t t = (uint32_t)arr + 1;
    for (uint32_t k = 0; k < i; k++) {
        t = j->toks[t].next;
    }
    return (int)t;
}

bool giii_json_eq(const giii_json_t *j, int tok, const char *s)
{
    const char *raw;
    uint32_t n;
    if (tok >= 0 && (uint32_t)tok < j->ntoks && plain(j, tok, &raw, &n) && n < 128) {
        return strncmp(raw, s, n) == 0 && s[n] == '\0'; /* what the copy below would give */
    }
    char buf[128];
    return tok >= 0 && giii_json_str(j, tok, buf, sizeof(buf)) == GIII_OK && strcmp(buf, s) == 0;
}

static size_t put_utf8(char *out, uint32_t cp)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xc0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3f));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xe0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
        out[2] = (char)(0x80 | (cp & 0x3f));
        return 3;
    }
    out[0] = (char)(0xf0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
    out[3] = (char)(0x80 | (cp & 0x3f));
    return 4;
}

giii_err_t giii_json_str(const giii_json_t *j, int tok, char *out, size_t cap)
{
    if (tok < 0 || (uint32_t)tok >= j->ntoks || j->toks[tok].type != GIII_JSON_STRING || cap == 0) {
        return GIII_ERR_INVALID_ARG;
    }
    const char *s = j->text;
    size_t o = 0;
    for (uint32_t i = j->toks[tok].start; i < j->toks[tok].end;) {
        char tmp[4];
        size_t n = 1;
        if (s[i] != '\\') {
            tmp[0] = s[i++];
        } else {
            char e = s[i + 1];
            i += 2;
            switch (e) {
            case 'b':
                tmp[0] = '\b';
                break;
            case 'f':
                tmp[0] = '\f';
                break;
            case 'n':
                tmp[0] = '\n';
                break;
            case 'r':
                tmp[0] = '\r';
                break;
            case 't':
                tmp[0] = '\t';
                break;
            case 'u': {
                uint32_t u = 0, lo = 0;
                read_u4(s, j->len, i, &u);
                i += 4;
                if (u >= 0xd800 && u <= 0xdbff) {
                    read_u4(s, j->len, i + 2, &lo);
                    i += 6;
                    u = 0x10000 + ((u - 0xd800) << 10) + (lo - 0xdc00);
                }
                if (u == 0) {
                    return GIII_ERR_CORRUPT; /* embedded NUL would truncate C strings */
                }
                n = put_utf8(tmp, u);
                break;
            }
            default:
                tmp[0] = e;
                break;
            }
        }
        if (o + n >= cap) {
            return GIII_ERR_OVERFLOW;
        }
        memcpy(out + o, tmp, n);
        o += n;
    }
    out[o] = '\0';
    return GIII_OK;
}

giii_err_t giii_json_u32(const giii_json_t *j, int tok, uint32_t *out)
{
    if (tok < 0 || (uint32_t)tok >= j->ntoks || j->toks[tok].type != GIII_JSON_NUMBER) {
        return GIII_ERR_INVALID_ARG;
    }
    uint64_t v = 0;
    for (uint32_t i = j->toks[tok].start; i < j->toks[tok].end; i++) {
        char c = j->text[i];
        if (c < '0' || c > '9') {
            return GIII_ERR_INVALID_ARG; /* '-', '.', 'e' */
        }
        v = v * 10 + (uint64_t)(c - '0');
        if (v > UINT32_MAX) {
            return GIII_ERR_OVERFLOW;
        }
    }
    *out = (uint32_t)v;
    return GIII_OK;
}

giii_err_t giii_json_bool(const giii_json_t *j, int tok, bool *out)
{
    if (tok < 0 || (uint32_t)tok >= j->ntoks) {
        return GIII_ERR_INVALID_ARG;
    }
    if (j->toks[tok].type == GIII_JSON_TRUE || j->toks[tok].type == GIII_JSON_FALSE) {
        *out = j->toks[tok].type == GIII_JSON_TRUE;
        return GIII_OK;
    }
    return GIII_ERR_INVALID_ARG;
}
