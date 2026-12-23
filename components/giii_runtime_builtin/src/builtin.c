#include "giii/runtime/builtin.h"

#include <stdio.h>
#include <string.h>

static const giii_builtin_app_t *find(const giii_builtin_runtime_t *rt, const char *id)
{
    for (size_t i = 0; i < rt->count; i++) {
        if (strcmp(rt->apps[i].id, id) == 0) {
            return &rt->apps[i];
        }
    }
    return NULL;
}

static giii_err_t validate(void *ctx, const giii_app_desc_t *app, char *why, size_t why_len)
{
    if (find(ctx, app->id) == NULL) {
        (void)snprintf(why, why_len, "%s is not built into this firmware", app->id);
        return GIII_ERR_NOT_FOUND;
    }
    return GIII_OK;
}

static giii_err_t create(void *ctx, giii_app_instance_t *inst, void **state)
{
    const giii_builtin_app_t *app = find(ctx, inst->desc->id);
    if (app == NULL) {
        return GIII_ERR_NOT_FOUND;
    }
    *state = (void *)app;
    return GIII_OK;
}

static giii_err_t deliver(void *ctx, giii_app_instance_t *inst, void *state, const giii_event_t *ev)
{
    giii_builtin_runtime_t *rt = ctx;
    const giii_builtin_app_t *app = state;
    if (ev->type != GIII_EVT_START) {
        return GIII_OK;
    }
    giii_app_args_t args = {.sdk_version = giii_sdk_runtime_version(), .app_id = app->id};
    int rc = app->main(&args);
    /* One-shot entry point: the app is done once main returns. */
    giii_sup_stop(rt->sup, inst->id, rc == 0 ? GIII_OK : GIII_ERR_IO);
    return GIII_OK;
}

void giii_builtin_runtime_init(giii_builtin_runtime_t *rt, giii_supervisor_t *sup,
                               const giii_builtin_app_t *apps, size_t count)
{
    memset(rt, 0, sizeof(*rt));
    rt->sup = sup;
    rt->apps = apps;
    rt->count = count;
    rt->runtime.name = "native-builtin";
    rt->runtime.isolated = false;
    rt->runtime.interruptible = false;
    rt->runtime.validate = validate;
    rt->runtime.create = create;
    rt->runtime.deliver = deliver;
    rt->runtime.ctx = rt;
}
