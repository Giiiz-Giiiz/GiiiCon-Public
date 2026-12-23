#include "giii/core/event.h"

#include <string.h>

giii_err_t giii_equeue_init(giii_equeue_t *q, giii_event_t *buf, uint16_t capacity,
                            uint16_t reserved_system)
{
    if (q == NULL || buf == NULL || capacity < 2 || reserved_system >= capacity) {
        return GIII_ERR_INVALID_ARG;
    }
    memset(q, 0, sizeof(*q));
    q->buf = buf;
    q->capacity = capacity;
    q->reserved_system = reserved_system;
    return GIII_OK;
}

static giii_event_t *at(giii_equeue_t *q, uint16_t i)
{
    return &q->buf[(q->head + i) % q->capacity];
}

/* Removes the element at logical position i, preserving order. */
static void remove_at(giii_equeue_t *q, uint16_t i)
{
    for (uint16_t j = i; j + 1 < q->count; j++) {
        *at(q, j) = *at(q, (uint16_t)(j + 1));
    }
    q->count--;
}

giii_err_t giii_equeue_push(giii_equeue_t *q, const giii_event_t *ev)
{
    bool system = giii_event_is_system(ev->type);
    if (!system && ev->key != 0) {
        for (uint16_t i = 0; i < q->count; i++) {
            giii_event_t *e = at(q, i);
            if (e->type == ev->type && e->key == ev->key) {
                *e = *ev; /* newest state wins, position kept */
                q->coalesced++;
                return GIII_OK;
            }
        }
    }
    if (!system && q->ordinary >= q->capacity - q->reserved_system) {
        /* Drop the oldest ordinary event to make room. */
        for (uint16_t i = 0; i < q->count; i++) {
            if (!giii_event_is_system(at(q, i)->type)) {
                remove_at(q, i);
                q->ordinary--;
                q->dropped++;
                break;
            }
        }
    }
    if (q->count >= q->capacity) {
        if (!system) {
            q->dropped++;
            return GIII_OK;
        }
        /* System event and the queue is full of system events: make room from ordinary. */
        bool freed = false;
        for (uint16_t i = 0; i < q->count; i++) {
            if (!giii_event_is_system(at(q, i)->type)) {
                remove_at(q, i);
                q->ordinary--;
                q->dropped++;
                freed = true;
                break;
            }
        }
        if (!freed) {
            return GIII_ERR_OVERFLOW;
        }
    }
    *at(q, q->count) = *ev;
    q->count++;
    if (!system) {
        q->ordinary++;
    }
    if (q->count > q->high_water) {
        q->high_water = q->count;
    }
    return GIII_OK;
}

bool giii_equeue_pop(giii_equeue_t *q, giii_event_t *out)
{
    if (q->count == 0) {
        return false;
    }
    *out = *at(q, 0);
    q->head = (uint16_t)((q->head + 1) % q->capacity);
    q->count--;
    if (!giii_event_is_system(out->type)) {
        q->ordinary--;
    }
    return true;
}

bool giii_equeue_pop_system(giii_equeue_t *q, giii_event_t *out)
{
    for (uint16_t i = 0; i < q->count; i++) {
        if (giii_event_is_system(at(q, i)->type)) {
            *out = *at(q, i);
            remove_at(q, i);
            return true;
        }
    }
    return false;
}

void giii_equeue_clear(giii_equeue_t *q)
{
    q->head = 0;
    q->count = 0;
    q->ordinary = 0;
}
