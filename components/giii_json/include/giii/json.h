/*
 * Bounded, strict JSON tokenizer for untrusted input (manifests, themes,
 * profiles, index metadata). No allocation: the caller provides the token
 * array. Rejects: depth over the limit, more tokens than provided, invalid
 * escapes / unpaired surrogates / control characters / invalid UTF-8,
 * non-standard numbers, trailing data, and duplicate object keys (which
 * would let two parsers disagree about what a manifest says).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_JSON_OBJECT = 1,
    GIII_JSON_ARRAY = 2,
    GIII_JSON_STRING = 3,
    GIII_JSON_NUMBER = 4,
    GIII_JSON_TRUE = 5,
    GIII_JSON_FALSE = 6,
    GIII_JSON_NULL = 7,
} giii_json_type_t;

typedef struct {
    uint8_t type;
    uint32_t start; /* for strings: first byte after the quote */
    uint32_t end;   /* exclusive; for strings: the closing quote */
    uint32_t count; /* objects: number of keys; arrays: number of elements */
    uint32_t next;  /* index of the token after this value (and its children) */
} giii_json_tok_t;

typedef struct {
    const char *text;
    size_t len;
    giii_json_tok_t *toks;
    uint32_t ntoks;
    uint32_t cap;
    uint16_t max_depth;
    size_t error_at; /* byte offset of the first error */
} giii_json_t;

giii_err_t giii_json_parse(giii_json_t *j, const char *text, size_t len, giii_json_tok_t *toks,
                           uint32_t cap, uint16_t max_depth);

/* Value token of `key` in object `obj`, or -1. */
int giii_json_find(const giii_json_t *j, int obj, const char *key);
/* i-th element of array `arr`, or -1. */
int giii_json_index(const giii_json_t *j, int arr, uint32_t i);
bool giii_json_eq(const giii_json_t *j, int tok, const char *s);
/* Unescapes a string token into out (NUL-terminated). GIII_ERR_OVERFLOW if it does not fit. */
giii_err_t giii_json_str(const giii_json_t *j, int tok, char *out, size_t cap);
/* Non-negative integer that fits in uint32; rejects fractions/exponents/negatives. */
giii_err_t giii_json_u32(const giii_json_t *j, int tok, uint32_t *out);
giii_err_t giii_json_bool(const giii_json_t *j, int tok, bool *out);

#ifdef __cplusplus
}
#endif
