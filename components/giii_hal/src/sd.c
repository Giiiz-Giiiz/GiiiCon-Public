#include "giii/hal/sd.h"
#include <string.h>

void giii_sd_init(giii_sd_t *sd, const giii_sd_ops_t *ops)
{
    memset(sd, 0, sizeof(*sd));
    sd->ops = *ops;
    sd->error = GIII_ERR_UNAVAILABLE;
}
giii_err_t giii_sd_mount(giii_sd_t *sd)
{
    if (sd->state == GIII_SD_EXPORTED)
        return GIII_ERR_BUSY;
    if (sd->state == GIII_SD_MOUNTED)
        return GIII_OK;
    sd->readonly = false;
    giii_err_t err = sd->ops.mount(sd->ops.ctx, &sd->readonly);
    sd->error = err;
    sd->state = err == GIII_OK                ? GIII_SD_MOUNTED
                : err == GIII_ERR_UNAVAILABLE ? GIII_SD_ABSENT
                                              : GIII_SD_FAILED;
    if (err == GIII_OK)
        sd->epoch++;
    return err;
}
giii_err_t giii_sd_export(giii_sd_t *sd)
{
    if (sd->state != GIII_SD_MOUNTED)
        return giii_sd_access(sd, false);
    /* Invalidates and closes application descriptors before flushing FAT. */
    sd->ops.invalidate(sd->ops.ctx);
    giii_err_t err = sd->ops.unmount(sd->ops.ctx);
    if (err != GIII_OK) {
        sd->state = GIII_SD_FAILED;
        sd->error = err;
        return err; /* failed detach is retained for explicit recovery */
    }
    err = sd->ops.expose(sd->ops.ctx, true);
    if (err != GIII_OK) {
        sd->state = GIII_SD_EXPORTED; /* exposure may have partially succeeded */
        sd->error = err;
        /* Failed exposure is withdrawn before attempting a local remount. */
        giii_err_t off = sd->ops.expose(sd->ops.ctx, false);
        if (off != GIII_OK)
            return off;
        sd->state = GIII_SD_FAILED;
        (void)giii_sd_mount(sd);
        return err;
    }
    sd->state = GIII_SD_EXPORTED;
    sd->epoch++;
    return GIII_OK;
}
giii_err_t giii_sd_finish(giii_sd_t *sd)
{
    if (sd->state != GIII_SD_EXPORTED)
        return GIII_ERR_STATE;
    giii_err_t err = sd->ops.expose(sd->ops.ctx, false);
    if (err != GIII_OK)
        return err; /* never remount while the PC still owns it */
    sd->state = GIII_SD_ABSENT;
    return giii_sd_mount(sd);
}
giii_err_t giii_sd_fault(giii_sd_t *sd, giii_err_t error)
{
    if (sd->state == GIII_SD_EXPORTED) {
        giii_err_t err = sd->ops.expose(sd->ops.ctx, false);
        if (err != GIII_OK)
            return err;
    }
    sd->ops.invalidate(sd->ops.ctx);
    giii_err_t detach = sd->ops.unmount(sd->ops.ctx);
    if (detach != GIII_OK) {
        sd->state = GIII_SD_FAILED;
        sd->error = detach;
        return detach; /* backend resources must remain alive until detached */
    }
    sd->state = error == GIII_ERR_UNAVAILABLE ? GIII_SD_ABSENT : GIII_SD_FAILED;
    sd->error = error;
    sd->epoch++;
    return GIII_OK;
}
giii_err_t giii_sd_access(const giii_sd_t *sd, bool write)
{
    if (sd->state == GIII_SD_EXPORTED)
        return GIII_ERR_BUSY;
    if (sd->state != GIII_SD_MOUNTED)
        return sd->error;
    return write && sd->readonly ? GIII_ERR_DENIED : GIII_OK;
}
giii_err_t giii_sd_format(giii_sd_t *sd)
{
    if (sd->ops.format == NULL)
        return GIII_ERR_UNSUPPORTED;
    if (sd->state == GIII_SD_EXPORTED)
        return GIII_ERR_BUSY;
    if (sd->state == GIII_SD_MOUNTED && sd->readonly)
        return GIII_ERR_DENIED;
    /* Same detach order as export: app descriptors go first, a refused detach keeps the card. */
    sd->ops.invalidate(sd->ops.ctx);
    giii_err_t err = sd->ops.unmount(sd->ops.ctx);
    if (err != GIII_OK) {
        sd->state = GIII_SD_FAILED;
        sd->error = err;
        return err; /* as with export: kept for an explicit retry */
    }
    sd->state = GIII_SD_ABSENT;
    sd->epoch++;
    err = sd->ops.format(sd->ops.ctx);
    if (err != GIII_OK) {
        if (err != GIII_ERR_DENIED && err != GIII_ERR_UNAVAILABLE) {
            sd->state = GIII_SD_FAILED;
            sd->error = err;
            return err;
        }
        (void)giii_sd_mount(sd); /* nothing was written */
        return err;
    }
    return giii_sd_mount(sd);
}
