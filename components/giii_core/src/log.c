#include "giii/core/log.h"

#include <stdio.h>
#include <string.h>

void giii_log_init(giii_log_t *log, giii_log_rec_t *recs, uint16_t capacity)
{
    memset(recs, 0, sizeof(*recs) * capacity);
    log->recs = recs;
    log->capacity = capacity;
    log->next = 0;
    log->seq = 0;
    log->min_level = GIII_LOG_LVL_INFO;
}

void giii_log_add(giii_log_t *log, int64_t t_us, uint8_t level, giii_owner_t owner, uint16_t code,
                  int32_t a, int32_t b, const char *text)
{
    if (log == NULL || log->capacity == 0 || level > log->min_level) {
        return;
    }
    giii_log_rec_t *r = &log->recs[log->next];
    r->t_us = t_us;
    r->seq = ++log->seq;
    r->level = level;
    r->owner = owner;
    r->code = code;
    r->a = a;
    r->b = b;
    (void)snprintf(r->text, sizeof(r->text), "%s", text != NULL ? text : "");
    log->next = (uint16_t)((log->next + 1) % log->capacity);
}

size_t giii_log_read(const giii_log_t *log, giii_log_rec_t *out, size_t max)
{
    size_t total = log->seq < log->capacity ? log->seq : log->capacity;
    size_t start = log->seq < log->capacity ? 0 : log->next;
    size_t n = 0;
    for (size_t i = 0; i < total && n < max; i++) {
        out[n++] = log->recs[(start + i) % log->capacity];
    }
    return n;
}

const giii_log_rec_t *giii_log_find_last(const giii_log_t *log, uint16_t code, giii_owner_t owner)
{
    const giii_log_rec_t *best = NULL;
    for (uint16_t i = 0; i < log->capacity; i++) {
        const giii_log_rec_t *r = &log->recs[i];
        if (r->seq == 0 || r->code != code) {
            continue;
        }
        if (owner != GIII_OWNER_NONE && r->owner != owner) {
            continue;
        }
        if (best == NULL || r->seq > best->seq) {
            best = r;
        }
    }
    return best;
}
