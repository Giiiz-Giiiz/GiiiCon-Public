#include <stdio.h>
#include <string.h>

#include "giii/usb/msc.h"

#define QUIESCE_US (10LL * 1000 * 1000)

const char *giii_msc_state_name(uint8_t state)
{
    static const char *names[] = {"normal", "quiesce", "exported", "ejected",
                                  "check",  "import",  "failed"};
    return state <= GIII_MSC_FAILED ? names[state] : "?";
}

static void set(giii_msc_t *m, uint8_t st, const char *why)
{
    m->state = st;
    m->since_us = m->now_us;
    (void)snprintf(m->why, sizeof(m->why), "%s", why != NULL ? why : "");
    if (m->ops.state != NULL) {
        m->ops.state(m->ops.ctx, st, m->why);
    }
}

void giii_msc_init(giii_msc_t *m, const giii_msc_ops_t *ops)
{
    memset(m, 0, sizeof(*m));
    m->ops = *ops;
}

giii_err_t giii_msc_start(giii_msc_t *m, int64_t now_us, char *why, size_t why_len)
{
    m->now_us = now_us;
    if (m->state != GIII_MSC_NORMAL) {
        (void)snprintf(why, why_len, "already %s", giii_msc_state_name(m->state));
        return GIII_ERR_BUSY;
    }
    m->unclean = false;
    m->host_seen = false;
    set(m, GIII_MSC_QUIESCE, "stopping apps that use the volume");
    giii_msc_tick(m, now_us);
    if (m->state == GIII_MSC_NORMAL) { /* refused straight away */
        (void)snprintf(why, why_len, "%s", m->why);
        return GIII_ERR_BUSY;
    }
    return GIII_OK;
}

static void withdraw(giii_msc_t *m, bool unclean, const char *why)
{
    if (m->ops.expose != NULL) {
        (void)m->ops.expose(m->ops.ctx, false);
    }
    m->unclean = unclean;
    m->unclean_count += unclean ? 1u : 0u;
    set(m, GIII_MSC_EJECTED, why);
}

void giii_msc_host_event(giii_msc_t *m, uint8_t ev)
{
    if (m->state != GIII_MSC_EXPORTED) {
        return; /* e.g. GONE after a clean eject */
    }
    if (ev == GIII_MSC_HOST_ATTACH) {
        m->host_seen = true;
    } else if (ev == GIII_MSC_HOST_EJECT) {
        withdraw(m, false, "ejected by the PC");
    } else if (ev == GIII_MSC_HOST_GONE) {
        /* Only a PC that saw the medium can have left writes half done. */
        withdraw(m, m->host_seen, m->host_seen ? "disconnected without eject" : "disconnected");
    }
}

void giii_msc_finish(giii_msc_t *m)
{
    if (m->state == GIII_MSC_QUIESCE) {
        set(m, GIII_MSC_NORMAL, "cancelled");
    } else if (m->state == GIII_MSC_EXPORTED) {
        withdraw(m, m->host_seen, "finished on the device");
    }
}

static void check_and_import(giii_msc_t *m)
{
    set(m, GIII_MSC_CHECK,
        m->unclean ? "checking the volume (removed without eject)" : "checking the volume");
    if (m->ops.mount != NULL && m->ops.mount(m->ops.ctx) != GIII_OK) {
        m->failures++;
        set(m, GIII_MSC_FAILED, "the volume does not mount; retry or reformat it");
        return;
    }
    set(m, GIII_MSC_IMPORT, "looking for packages");
    if (m->ops.import != NULL) {
        m->ops.import(m->ops.ctx, m->unclean);
    }
    set(m, GIII_MSC_NORMAL, m->unclean ? "done (removed without eject)" : "done");
}

void giii_msc_tick(giii_msc_t *m, int64_t now_us)
{
    m->now_us = now_us;
    if (m->state == GIII_MSC_QUIESCE) {
        char why[96] = "";
        giii_err_t err =
            m->ops.quiesce != NULL ? m->ops.quiesce(m->ops.ctx, why, sizeof(why)) : GIII_OK;
        if (err == GIII_ERR_AGAIN) {
            if (now_us - m->since_us > QUIESCE_US) {
                set(m, GIII_MSC_NORMAL, "apps did not stop in time; nothing was exported");
            }
            return;
        }
        if (err != GIII_OK) {
            set(m, GIII_MSC_NORMAL, why[0] ? why : "export refused");
            return;
        }
        if (m->ops.unmount != NULL && m->ops.unmount(m->ops.ctx) != GIII_OK) {
            if (m->ops.mount != NULL) {
                (void)m->ops.mount(m->ops.ctx);
            }
            set(m, GIII_MSC_NORMAL, "could not flush the volume; nothing was exported");
            return;
        }
        if (m->ops.expose != NULL && m->ops.expose(m->ops.ctx, true) != GIII_OK) {
            if (m->ops.mount != NULL) {
                (void)m->ops.mount(m->ops.ctx);
            }
            set(m, GIII_MSC_NORMAL, "USB storage did not start");
            return;
        }
        m->exports++;
        set(m, GIII_MSC_EXPORTED, "connected to the PC: copy files, then eject");
    } else if (m->state == GIII_MSC_EJECTED) {
        check_and_import(m);
    }
}

giii_err_t giii_msc_recover(giii_msc_t *m, bool format)
{
    if (m->state != GIII_MSC_FAILED) {
        return GIII_ERR_STATE;
    }
    if (format && (m->ops.format == NULL || m->ops.format(m->ops.ctx) != GIII_OK)) {
        return GIII_ERR_IO;
    }
    m->unclean = false;
    check_and_import(m);
    return m->state == GIII_MSC_NORMAL ? GIII_OK : GIII_ERR_CORRUPT;
}

bool giii_msc_busy(const giii_msc_t *m)
{
    return m->state != GIII_MSC_NORMAL;
}

giii_err_t giii_msc_acquire(const giii_msc_t *m, const char *who, char *why, size_t why_len)
{
    if (m->state == GIII_MSC_NORMAL) {
        return GIII_OK;
    }
    if (why != NULL && why_len > 0) {
        (void)snprintf(why, why_len, "%s: the volume is %s over USB", who != NULL ? who : "",
                       m->state == GIII_MSC_EXPORTED ? "connected to a PC"
                                                     : giii_msc_state_name(m->state));
    }
    return GIII_ERR_BUSY;
}
