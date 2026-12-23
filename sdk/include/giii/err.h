/*
 * GiiiCon SDK — error codes shared by every service and runtime (Experimental).
 *
 * UNSUPPORTED means the board/OS does not have the feature at all, UNAVAILABLE
 * means it exists but cannot be used right now (failed, absent card, ...).
 * QUOTA and BUSY carry details through the call that returned them.
 */
#ifndef GIII_ERR_H
#define GIII_ERR_H

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    GIII_OK = 0,
    GIII_ERR_INVALID_ARG = -1,
    GIII_ERR_NO_MEM = -2,
    GIII_ERR_NOT_FOUND = -3,
    GIII_ERR_BUSY = -4,
    GIII_ERR_DENIED = -5,
    GIII_ERR_TIMEOUT = -6,
    GIII_ERR_CANCELLED = -7,
    GIII_ERR_STALE_HANDLE = -8,
    GIII_ERR_UNSUPPORTED = -9,
    GIII_ERR_UNAVAILABLE = -10,
    GIII_ERR_QUOTA = -11,
    GIII_ERR_STATE = -12,
    GIII_ERR_INCOMPATIBLE = -13,
    GIII_ERR_IO = -14,
    GIII_ERR_CORRUPT = -15,
    GIII_ERR_NO_SPACE = -16,
    GIII_ERR_OVERFLOW = -17,
    GIII_ERR_EXISTS = -18,
    GIII_ERR_AGAIN = -19,
} giii_err_t;

/* Stable, English identifier for logs ("GIII_ERR_BUSY"); never NULL. */
const char *giii_err_name(giii_err_t err);

#ifdef __cplusplus
}
#endif

#endif /* GIII_ERR_H */
