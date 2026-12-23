/* Basic identifiers shared by the OS core. Internal; apps only see opaque handles. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "giii/err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Owner of a resource: an app instance id, or GIII_OWNER_OS for the OS itself. */
typedef uint16_t giii_owner_t;
#define GIII_OWNER_OS ((giii_owner_t)0)
#define GIII_OWNER_NONE ((giii_owner_t)0xffff)

/* Opaque handle: [type:6][generation:10][index:16]. 0 is never valid. */
typedef uint32_t giii_handle_t;
#define GIII_HANDLE_INVALID ((giii_handle_t)0)

typedef enum {
    GIII_HTYPE_ANY = 0,
    GIII_HTYPE_LEASE = 1,
    GIII_HTYPE_REQUEST = 2,
    GIII_HTYPE_FILE = 3,
    GIII_HTYPE_SUBSCRIPTION = 4,
    GIII_HTYPE_TIMER = 5,
    GIII_HTYPE_SURFACE = 6,
    GIII_HTYPE_STREAM = 7,
    GIII_HTYPE_SOCKET = 8,
    GIII_HTYPE_BLE = 9,
    GIII_HTYPE_BUS = 10,
    GIII_HTYPE_INTENT = 11,
    GIII_HTYPE_BUFFER = 12,
    GIII_HTYPE_USER_FIRST = 32, /* services may define types from here */
    GIII_HTYPE_MAX = 63,
} giii_handle_type_t;

#ifdef __cplusplus
}
#endif
