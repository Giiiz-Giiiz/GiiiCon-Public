/*
 * Bounded per-owner event queues.
 *
 * System events (lifecycle, HOME, lease revocation, request completion) use a
 * reserved part of the queue and are never dropped by app-generated floods.
 * Ordinary events can be coalesced by key (e.g. pointer move) and, when the
 * queue is full, the oldest ordinary event is dropped and counted.
 */
#pragma once

#include "giii/core/types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_EVT_NONE = 0,
    /* lifecycle / system — never dropped */
    GIII_EVT_START = 1,
    GIII_EVT_FOREGROUND = 2,
    GIII_EVT_BACKGROUND = 3,
    GIII_EVT_SUSPEND = 4,
    GIII_EVT_RESUME = 5,
    GIII_EVT_STOP = 6,
    GIII_EVT_LEASE_GRANTED = 7,
    GIII_EVT_LEASE_REVOKED = 8,
    GIII_EVT_REQUEST_DONE = 9,
    GIII_EVT_PERMISSION_CHANGED = 10,
    GIII_EVT_INTENT = 11,
    GIII_EVT_LOW_MEMORY = 12,
    GIII_EVT_STORAGE_CHANGED = 13, /* a = 1 mounted / 0 removed */
    GIII_EVT_TIME_CHANGED = 14, /* wall clock jumped: a = delta seconds (clamped), b = new source */
    GIII_EVT_JOB = 15,          /* a background job is due: a = job id, b = runs missed */
    GIII_EVT_POWER = 16,        /* a = GIII_PWR_ACT_* (save now, screen off, ...) */
    GIII_EVT_SYSTEM_LAST = 63,
    /* ordinary — may be coalesced or dropped under pressure */
    GIII_EVT_TICK = 64,
    GIII_EVT_INPUT = 65,
    GIII_EVT_SENSOR = 66,
    GIII_EVT_TIMER = 67,
    GIII_EVT_USER = 128,
} giii_event_type_t;

typedef struct {
    uint16_t type;
    uint16_t key; /* coalescing key within the type; 0 = never coalesce */
    giii_handle_t handle;
    int32_t a;
    int32_t b;
    int64_t t_us;
} giii_event_t;

static inline bool giii_event_is_system(uint16_t type)
{
    return type > GIII_EVT_NONE && type <= GIII_EVT_SYSTEM_LAST;
}

typedef struct {
    giii_event_t *buf;
    uint16_t capacity;
    uint16_t reserved_system; /* slots ordinary events may never occupy */
    uint16_t head;
    uint16_t count;
    uint16_t ordinary;
    uint32_t dropped;
    uint32_t coalesced;
    uint32_t high_water;
} giii_equeue_t;

giii_err_t giii_equeue_init(giii_equeue_t *q, giii_event_t *buf, uint16_t capacity,
                            uint16_t reserved_system);
/* GIII_ERR_OVERFLOW only when even the reserved system space is exhausted. */
giii_err_t giii_equeue_push(giii_equeue_t *q, const giii_event_t *ev);
bool giii_equeue_pop(giii_equeue_t *q, giii_event_t *out);
/* Removes the oldest system event, skipping ahead of queued ordinary events. */
bool giii_equeue_pop_system(giii_equeue_t *q, giii_event_t *out);
void giii_equeue_clear(giii_equeue_t *q);

#ifdef __cplusplus
}
#endif
