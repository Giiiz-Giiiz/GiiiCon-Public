#include "native_glue.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_elf.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "private/elf_symbol.h"
#include "sdkconfig.h"

static const char *TAG = "giii.native";

#define TLS_INDEX 1 /* FreeRTOS thread-local slot: the app a task belongs to */
/* past the configured slots, FreeRTOS reads another slot's deletion callback (sdkconfig) */
_Static_assert(TLS_INDEX < CONFIG_FREERTOS_THREAD_LOCAL_STORAGE_POINTERS,
               "native_glue needs its own FreeRTOS thread-local storage slot");
#define DISABLED_FILE "/data/dev.giiicon.os/native-disabled"
#define GUARD_MAGIC 0x4E475244u

static native_glue_config_t s_cfg;
static giii_native_runtime_t *s_rt;
static giii_native_host_t s_host;
static giii_native_loader_t s_loader;
static SemaphoreHandle_t s_lock;

/* Survives a reset: the native app whose code was live when the device went down. */
static RTC_NOINIT_ATTR struct {
    uint32_t magic;
    char id[65];
} s_guard;
static char s_disabled_now[65];

/* --- the loader backend ---------------------------------------------------------------- */

static uintptr_t resolve(const char *name)
{
    /* the checker already allowed only names of the app's ABI (expert ones with the note) */
    void *p = giii_native_symbol(name, false);
    if (p == NULL) {
        p = giii_native_symbol(name, true);
    }
    return (uintptr_t)p;
}

static giii_err_t load(void *ctx, const uint8_t *elf, size_t len, void **module,
                       giii_native_main_fn *entry, char *why, size_t why_len)
{
    (void)ctx;
    (void)len;
    esp_elf_t *e = heap_caps_calloc(1, sizeof(*e), MALLOC_CAP_INTERNAL);
    if (e == NULL) {
        return GIII_ERR_NO_MEM;
    }
    int r = esp_elf_init(e);
    if (r == 0) {
        r = esp_elf_relocate(e, elf);
    }
    if (r != 0 || e->entry == NULL) {
        (void)snprintf(why, why_len, "elf_loader: %d (out of executable memory?)", r);
        esp_elf_deinit(e);
        heap_caps_free(e);
        return r == -ENOMEM ? GIII_ERR_NO_MEM : GIII_ERR_CORRUPT;
    }
    *module = e;
    *entry = (giii_native_main_fn)(void *)e->entry; /* -e giii_native_main */
    return GIII_OK;
}

static void unload(void *ctx, void *module)
{
    (void)ctx;
    esp_elf_deinit(module);
    heap_caps_free(module);
}

typedef struct {
    void (*fn)(void *);
    void *arg;
    void *app;
    volatile bool done;
    TaskHandle_t handle;
} task_t;

static void trampoline(void *p)
{
    task_t *t = p;
    vTaskSetThreadLocalStoragePointer(NULL, TLS_INDEX, t->app);
    giii_native_task_body(t->app, t->fn, t->arg);
    t->done = true;
    vTaskDelete(NULL);
}

static giii_err_t task_start(void *ctx, void (*fn)(void *), void *arg, uint32_t stack, int32_t prio,
                             void *app, void **out)
{
    (void)ctx;
    task_t *t = heap_caps_calloc(1, sizeof(*t), MALLOC_CAP_INTERNAL);
    if (t == NULL) {
        return GIII_ERR_NO_MEM;
    }
    t->fn = fn;
    t->arg = arg;
    t->app = app;
    /* app tasks stay below the OS task and the audio task */
    if (xTaskCreatePinnedToCore(trampoline, "giii.app", stack, t, (UBaseType_t)prio, &t->handle,
                                1) != pdPASS) {
        heap_caps_free(t);
        return GIII_ERR_NO_MEM;
    }
    *out = t;
    return GIII_OK;
}

static bool task_join(void *ctx, void *task, uint32_t ms)
{
    (void)ctx;
    task_t *t = task;
    for (uint32_t waited = 0; !t->done && waited < ms; waited += 10) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (!t->done) {
        return false;
    }
    vTaskDelay(1); /* let vTaskDelete finish */
    heap_caps_free(t);
    return true;
}

static void *task_app(void *ctx)
{
    (void)ctx;
    return pvTaskGetThreadLocalStoragePointer(NULL, TLS_INDEX);
}

static void *dma_alloc(void *ctx, size_t n)
{
    (void)ctx;
    return heap_caps_malloc(n, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
}

static void dma_free(void *ctx, void *p)
{
    (void)ctx;
    heap_caps_free(p);
}

static void lock(void *ctx)
{
    (void)ctx;
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void *ctx)
{
    (void)ctx;
    xSemaphoreGive(s_lock);
}

/* --- crash guard and the disabled list -------------------------------------------------- */

static bool listed(const char *id)
{
    const giii_fs_t *fs = s_cfg.sysfs;
    char buf[1024];
    int fd = fs != NULL ? fs->open(fs->ctx, DISABLED_FILE, GIII_FS_READ) : -1;
    long n = fd >= 0 ? fs->read(fs->ctx, fd, buf, sizeof(buf) - 1) : 0;
    if (fd >= 0) {
        (void)fs->close(fs->ctx, fd);
    }
    buf[n > 0 ? n : 0] = '\0';
    char *save = NULL;
    for (char *line = strtok_r(buf, "\n", &save); line != NULL;
         line = strtok_r(NULL, "\n", &save)) {
        if (strcmp(line, id) == 0) {
            return true;
        }
    }
    return strcmp(s_disabled_now, id) == 0;
}

static void write_list(const char *add, const char *remove)
{
    const giii_fs_t *fs = s_cfg.sysfs;
    if (fs == NULL) {
        return;
    }
    char old[1024] = "", out[1100] = "";
    int fd = fs->open(fs->ctx, DISABLED_FILE, GIII_FS_READ);
    long n = fd >= 0 ? fs->read(fs->ctx, fd, old, sizeof(old) - 1) : 0;
    if (fd >= 0) {
        (void)fs->close(fs->ctx, fd);
    }
    old[n > 0 ? n : 0] = '\0';
    size_t used = 0;
    char *save = NULL;
    for (char *line = strtok_r(old, "\n", &save); line != NULL;
         line = strtok_r(NULL, "\n", &save)) {
        if ((remove == NULL || strcmp(line, remove) != 0) &&
            (add == NULL || strcmp(line, add) != 0) && used + strlen(line) + 2 < sizeof(out)) {
            used += (size_t)snprintf(out + used, sizeof(out) - used, "%s\n", line);
        }
    }
    if (add != NULL && used + strlen(add) + 2 < sizeof(out)) {
        used += (size_t)snprintf(out + used, sizeof(out) - used, "%s\n", add);
    }
    fd = fs->open(fs->ctx, DISABLED_FILE, GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_TRUNCATE);
    if (fd >= 0) {
        (void)fs->write(fs->ctx, fd, out, used);
        (void)fs->close(fs->ctx, fd);
    }
}

static void running(void *ctx, const char *id, bool on)
{
    (void)ctx;
    if (on) {
        (void)snprintf(s_guard.id, sizeof(s_guard.id), "%s", id);
        s_guard.magic = GUARD_MAGIC;
    } else if (strcmp(s_guard.id, id) == 0) {
        s_guard.magic = 0;
        s_guard.id[0] = '\0';
    }
}

static bool disabled(void *ctx, const char *id)
{
    (void)ctx;
    bool off = listed(id);
    if (off) {
        ESP_LOGW(TAG, "%s is disabled (it crashed the device): reinstall or re-enable it", id);
    }
    return off;
}

static void reboot_recovery(void *ctx, const char *why)
{
    (void)ctx;
    ESP_LOGE(TAG, "%s: restarting (the app is disabled at the next boot)", why);
    esp_restart(); /* the guard is still set: the next boot disables the app */
}

void native_glue_enable(const char *id)
{
    write_list(NULL, id);
    if (strcmp(s_disabled_now, id) == 0) {
        s_disabled_now[0] = '\0';
    }
}

bool native_glue_disabled(const char *id)
{
    return listed(id);
}

const char *native_glue_disabled_now(void)
{
    return s_disabled_now;
}

/* --- lifecycle ------------------------------------------------------------------------- */

static int64_t clock_us(void *ctx)
{
    (void)ctx;
    return esp_timer_get_time();
}

#define TICK_US (33 * 1000) /* ~30 frames per second, as Lua apps get (docs/os/lua.md) */

void native_glue_poll(int64_t now_us)
{
    static int64_t next;
    if (s_rt == NULL) {
        return;
    }
    giii_native_poll(s_rt);
    if (now_us < next) {
        return;
    }
    next = now_us + TICK_US;
    /* the foreground native app gets TICK too (the SDK template draws on it) */
    giii_sup_diag_t d;
    giii_sup_diag(s_cfg.sup, &d);
    giii_app_instance_t *a =
        d.foreground != GIII_OWNER_NONE ? giii_sup_app(s_cfg.sup, d.foreground) : NULL;
    if (a != NULL && a->runtime == &s_rt->runtime) {
        giii_event_t e = {.type = GIII_EVT_TICK, .key = 0x7401, .t_us = now_us}; /* coalesced */
        (void)giii_sup_post(s_cfg.sup, a->id, &e);
    }
}

void native_glue_start(const native_glue_config_t *cfg)
{
    s_cfg = *cfg;
#if !CONFIG_GIII_NATIVE_ELF
    ESP_LOGI(TAG, "native ELF apps are off in this build (memory protection on, ADR-012)");
    return;
#endif
    /* a native app was live when the device went down: keep it off until reinstalled */
    esp_reset_reason_t why = esp_reset_reason();
    /* a reset the host asked for (flashing, opening the serial port) is not the app's doing */
    bool by_host = why == ESP_RST_USB || why == ESP_RST_JTAG;
    if (s_guard.magic == GUARD_MAGIC && by_host) {
        ESP_LOGI(TAG, "reset by the host while %.64s ran: not counted as a crash", s_guard.id);
    }
    if (s_guard.magic == GUARD_MAGIC && why != ESP_RST_POWERON && !by_host) {
        s_guard.id[sizeof(s_guard.id) - 1] = '\0';
        (void)snprintf(s_disabled_now, sizeof(s_disabled_now), "%s", s_guard.id);
        write_list(s_disabled_now, NULL);
        ESP_LOGW(TAG, "disabled %s: the device reset (reason %d) while it ran", s_disabled_now,
                 (int)why);
    }
    s_guard.magic = 0;
    if (cfg->safe_mode) {
        ESP_LOGW(TAG, "safe mode: native apps are not loaded");
        return;
    }
    s_lock = xSemaphoreCreateMutex();
    elf_set_symbol_resolver(resolve);
    s_loader = (giii_native_loader_t){.load = load,
                                      .unload = unload,
                                      .task_start = task_start,
                                      .task_join = task_join,
                                      .task_app = task_app,
                                      .dma_alloc = dma_alloc,
                                      .dma_free = dma_free,
                                      .lock = lock,
                                      .unlock = unlock};
    s_host = (giii_native_host_t){.services = cfg->services,
                                  .running = running,
                                  .disabled = disabled,
                                  .reboot_recovery = reboot_recovery};
    s_rt = heap_caps_malloc_prefer(sizeof(*s_rt), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (s_lock == NULL || s_rt == NULL ||
        giii_native_runtime_init(s_rt, cfg->sup, &s_host, &s_loader) != GIII_OK) {
        ESP_LOGE(TAG, "native runtime unavailable");
        s_rt = NULL;
        return;
    }
    s_rt->now_us = clock_us;
    if (giii_sup_add_runtime(cfg->sup, &s_rt->runtime) != GIII_OK) {
        ESP_LOGE(TAG, "no runtime slot for native-elf");
        return;
    }
    ESP_LOGI(TAG, "native ELF runtime (ABI %d.%d, elf_loader 1.3.3)", GIII_NATIVE_ABI_MAJOR,
             GIII_NATIVE_ABI_MINOR);
}
