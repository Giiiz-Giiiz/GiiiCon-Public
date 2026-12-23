#include "giii/err.h"

const char *giii_err_name(giii_err_t err)
{
    switch (err) {
    case GIII_OK:
        return "GIII_OK";
    case GIII_ERR_INVALID_ARG:
        return "GIII_ERR_INVALID_ARG";
    case GIII_ERR_NO_MEM:
        return "GIII_ERR_NO_MEM";
    case GIII_ERR_NOT_FOUND:
        return "GIII_ERR_NOT_FOUND";
    case GIII_ERR_BUSY:
        return "GIII_ERR_BUSY";
    case GIII_ERR_DENIED:
        return "GIII_ERR_DENIED";
    case GIII_ERR_TIMEOUT:
        return "GIII_ERR_TIMEOUT";
    case GIII_ERR_CANCELLED:
        return "GIII_ERR_CANCELLED";
    case GIII_ERR_STALE_HANDLE:
        return "GIII_ERR_STALE_HANDLE";
    case GIII_ERR_UNSUPPORTED:
        return "GIII_ERR_UNSUPPORTED";
    case GIII_ERR_UNAVAILABLE:
        return "GIII_ERR_UNAVAILABLE";
    case GIII_ERR_QUOTA:
        return "GIII_ERR_QUOTA";
    case GIII_ERR_STATE:
        return "GIII_ERR_STATE";
    case GIII_ERR_INCOMPATIBLE:
        return "GIII_ERR_INCOMPATIBLE";
    case GIII_ERR_IO:
        return "GIII_ERR_IO";
    case GIII_ERR_CORRUPT:
        return "GIII_ERR_CORRUPT";
    case GIII_ERR_NO_SPACE:
        return "GIII_ERR_NO_SPACE";
    case GIII_ERR_OVERFLOW:
        return "GIII_ERR_OVERFLOW";
    case GIII_ERR_EXISTS:
        return "GIII_ERR_EXISTS";
    case GIII_ERR_AGAIN:
        return "GIII_ERR_AGAIN";
    }
    return "GIII_ERR_UNKNOWN";
}
