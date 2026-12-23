#include <string.h>

#include "giii/audio/audio.h"

/* head/tail grow forever (mod 2^32); acquire/release keeps the SPSC handoff safe across cores. */

giii_err_t giii_aring_init(giii_aring_t *r, int16_t *buf, uint32_t cap)
{
    if (r == NULL || buf == NULL || cap == 0 || (cap & (cap - 1)) != 0) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(r, 0, sizeof(*r));
    r->buf = buf;
    r->cap = cap;
    return GIII_OK;
}

uint32_t giii_aring_avail(const giii_aring_t *r)
{
    uint32_t head = __atomic_load_n(&r->head, __ATOMIC_ACQUIRE);
    uint32_t tail = __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE);
    return head - tail;
}

uint32_t giii_aring_space(const giii_aring_t *r)
{
    return r->cap - giii_aring_avail(r);
}

uint32_t giii_aring_write(giii_aring_t *r, const int16_t *src, uint32_t n)
{
    uint32_t head = __atomic_load_n(&r->head, __ATOMIC_RELAXED);
    uint32_t tail = __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE);
    uint32_t space = r->cap - (head - tail);
    uint32_t w = n < space ? n : space;
    uint32_t at = head & (r->cap - 1);
    uint32_t first = w < r->cap - at ? w : r->cap - at;
    memcpy(&r->buf[at], src, first * sizeof(int16_t));
    memcpy(r->buf, src + first, (w - first) * sizeof(int16_t));
    __atomic_store_n(&r->head, head + w, __ATOMIC_RELEASE);
    r->overruns += n - w;
    return w;
}

uint32_t giii_aring_read(giii_aring_t *r, int16_t *dst, uint32_t n)
{
    uint32_t tail = __atomic_load_n(&r->tail, __ATOMIC_RELAXED);
    uint32_t head = __atomic_load_n(&r->head, __ATOMIC_ACQUIRE);
    uint32_t avail = head - tail;
    uint32_t rd = n < avail ? n : avail;
    uint32_t at = tail & (r->cap - 1);
    uint32_t first = rd < r->cap - at ? rd : r->cap - at;
    memcpy(dst, &r->buf[at], first * sizeof(int16_t));
    memcpy(dst + first, r->buf, (rd - first) * sizeof(int16_t));
    __atomic_store_n(&r->tail, tail + rd, __ATOMIC_RELEASE);
    return rd;
}
