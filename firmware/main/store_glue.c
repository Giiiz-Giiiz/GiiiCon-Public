#include "store_glue.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "giii/buildinfo.h"
#include "giii/index/fetch_http.h"
#include "giii/index/index.h"
#include "sdkconfig.h"
#include "shell_glue.h"
#include "usb_glue.h"

static const char *TAG = "giii.store";

extern const uint8_t s_root_start[] asm("_binary_giii_index_root_start");
extern const uint8_t s_root_end[] asm("_binary_giii_index_root_end");

typedef struct {
    uint8_t kind; /* 1 refresh, 2 download one planned item */
    bool replace; /* the owner confirmed replacing another publisher's copy */
    giii_idx_entry_t entry;
} store_req_t;

typedef struct {
    giii_idx_entry_t entry;
    char path[64];
    giii_err_t err; /* the download failed: report it, nothing to install */
    bool replace;
} store_job_t;

static store_glue_config_t s_cfg;
static giii_index_t *s_idx;
static giii_idx_http_t s_http;
static SemaphoreHandle_t s_lock;
static QueueHandle_t s_reqs, s_jobs;
static int64_t s_last_refresh_us = -1;
static uint32_t s_seq;
static bool s_cat_valid; /* the shell's copy of the catalog is current (store_glue_catalog) */

static int64_t now_fn(void *ctx, bool *trusted)
{
    (void)ctx;
    giii_wall_t w = giii_clock_wall(s_cfg.clock);
    *trusted = w.source != GIII_TIME_UNKNOWN;
    return w.epoch_s;
}

static void use_mirrors(void)
{
    s_http.nbase = 1;
    for (uint8_t i = 0; i < s_idx->snap.nmirrors && s_http.nbase < 1 + GIII_IDX_MAX_MIRRORS; i++) {
        if (strcmp(s_idx->snap.mirrors[i], CONFIG_GIII_INDEX_URL) != 0) {
            s_http.base[s_http.nbase++] = s_idx->snap.mirrors[i];
        }
    }
}

/* Worker: the download only; planning and installing happen on the OS task (package manager). */
static void do_download(const giii_idx_entry_t *e, bool replace)
{
    store_job_t *job =
        heap_caps_malloc_prefer(sizeof(*job), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (job == NULL) {
        return;
    }
    job->entry = *e;
    job->replace = replace;
    (void)snprintf(job->path, sizeof(job->path), "/staging/store-%u.giii", (unsigned)++s_seq);
    job->err = giii_index_download(s_idx, e, s_cfg.sysfs, job->path, NULL);
    if (job->err != GIII_OK) {
        ESP_LOGW(TAG, "download %s: %s (%s)", e->id, giii_err_name(job->err), s_idx->why);
    }
    /* success or not, the OS task tells the owner how it ended */
    if (xQueueSend(s_jobs, job, pdMS_TO_TICKS(1000)) != pdTRUE) {
        ESP_LOGW(TAG, "download %s: result queue full", e->id);
    }
    heap_caps_free(job);
}

static void worker(void *arg)
{
    (void)arg;
    store_req_t *r = heap_caps_malloc_prefer(sizeof(*r), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    for (; r != NULL;) {
        if (xQueueReceive(s_reqs, r, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        (void)xSemaphoreTake(s_lock, portMAX_DELAY);
        if (r->kind == 1) {
            giii_err_t err = giii_index_refresh(s_idx);
            if (err == GIII_OK) {
                use_mirrors();
            }
            s_cat_valid = false; /* the snapshot may have changed: rebuild on the next lookup */
            ESP_LOGI(TAG, "refresh: %s %s (snapshot v%u%s)", giii_err_name(err), s_idx->why,
                     (unsigned)s_idx->snap.version,
                     s_idx->time_unverified ? ", clock not set" : "");
        } else {
            do_download(&r->entry, r->replace);
        }
        (void)xSemaphoreGive(s_lock);
    }
    vTaskDelete(NULL);
}

void store_glue_start(const store_glue_config_t *cfg)
{
    s_cfg = *cfg;
    if (cfg->sysfs == NULL) {
        return;
    }
    s_idx = heap_caps_malloc_prefer(sizeof(*s_idx), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    s_lock = xSemaphoreCreateMutex();
    /* ~35 KB of catalog entries: PSRAM, so they do not take the scarce internal RAM (only
     * tasks touch them, never an ISR or flash-write code) */
    s_reqs = xQueueCreateWithCaps(GIII_IDX_MAX_DEPS + 2, sizeof(store_req_t), MALLOC_CAP_SPIRAM);
    s_jobs = xQueueCreateWithCaps(GIII_IDX_MAX_DEPS + 1, sizeof(store_job_t), MALLOC_CAP_SPIRAM);
    if (s_idx == NULL || s_lock == NULL || s_reqs == NULL || s_jobs == NULL) {
        ESP_LOGE(TAG, "store disabled (memory)");
        s_idx = NULL;
        return;
    }
    s_http.base[0] = CONFIG_GIII_INDEX_URL;
    s_http.nbase = 1;
    s_http.timeout_ms = 15000;
    giii_index_config_t ic = {.fs = cfg->sysfs,
                              .dir = "/data/dev.giiicon.os/index",
                              .anchor = s_root_start,
                              .anchor_len = (size_t)(s_root_end - s_root_start),
                              .get = giii_idx_http_get,
                              .get_ctx = &s_http,
                              .now = now_fn,
                              .build_epoch = giii_build_info()->commit_epoch};
    giii_err_t err = giii_index_init(s_idx, &ic);
    if (err != GIII_OK) {
        ESP_LOGE(TAG, "index unavailable: %s%s", giii_err_name(err),
                 err == GIII_ERR_NO_MEM ? " (needs PSRAM)" : " (trust anchor rejected)");
        s_idx = NULL;
        return;
    }
    use_mirrors();
    ESP_LOGI(TAG, "index: root v%u, cached snapshot %s", (unsigned)s_idx->root.version,
             s_idx->have_snap ? "yes" : "none");
    if (xTaskCreatePinnedToCore(worker, "giii.store", 8192, NULL, 3, NULL, 0) != pdPASS) {
        s_idx = NULL;
    }
}

bool store_glue_request_refresh(void)
{
    if (s_idx == NULL) {
        return false;
    }
    store_req_t *r = heap_caps_calloc_prefer(1, sizeof(*r), 2, MALLOC_CAP_SPIRAM,
                                             MALLOC_CAP_INTERNAL); /* ~1 KB */
    bool ok = r != NULL && (r->kind = 1, xQueueSend(s_reqs, r, 0) == pdTRUE);
    heap_caps_free(r);
    return ok;
}

int store_glue_request_install(const char *id, bool replace)
{
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    if (s_idx == NULL || pm == NULL) {
        return GIII_ERR_UNAVAILABLE;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
        return GIII_ERR_BUSY;
    }
    giii_idx_plan_t *plan =
        heap_caps_malloc_prefer(sizeof(*plan), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    giii_err_t err = plan != NULL ? giii_index_plan(s_idx, pm, id, plan) : GIII_ERR_NO_MEM;
    if (err != GIII_OK) {
        ESP_LOGW(TAG, "install %s: %s (%s)", id, giii_err_name(err), s_idx->why);
    }
    (void)xSemaphoreGive(s_lock);
    store_req_t *r = heap_caps_malloc_prefer(sizeof(*r), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    for (uint8_t i = 0; err == GIII_OK && r != NULL && i < plan->n; i++) {
        r->kind = 2;
        r->replace = replace && strcmp(plan->items[i].id, id) == 0; /* only what was confirmed */
        r->entry = plan->items[i];
        if (xQueueSend(s_reqs, r, 0) != pdTRUE) {
            err = GIII_ERR_BUSY;
        }
    }
    heap_caps_free(r);
    heap_caps_free(plan);
    return err;
}

void store_glue_poll(int64_t now_us)
{
    if (s_idx == NULL) {
        return;
    }
    int64_t every = (int64_t)CONFIG_GIII_INDEX_REFRESH_HOURS * 3600 * 1000000;
    if (s_cfg.online != NULL && s_cfg.online() &&
        (s_last_refresh_us < 0 || now_us - s_last_refresh_us > every)) {
        s_last_refresh_us = now_us;
        (void)store_glue_request_refresh();
    }
    giii_pkgmgr_t *pm = usb_glue_pkgmgr();
    if (pm == NULL || uxQueueMessagesWaiting(s_jobs) == 0 || xSemaphoreTake(s_lock, 0) != pdTRUE) {
        return; /* nothing to install, or the worker holds the index: try next tick */
    }
    store_job_t *job =
        heap_caps_malloc_prefer(sizeof(*job), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (job == NULL || xQueueReceive(s_jobs, job, 0) != pdTRUE) {
        heap_caps_free(job);
        (void)xSemaphoreGive(s_lock);
        return;
    }
    giii_install_result_t *res =
        heap_caps_malloc_prefer(sizeof(*res), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    giii_err_t err = job->err;
    if (err == GIII_OK) {
        err = res != NULL ? giii_index_install(s_idx, pm, &job->entry, job->path, job->replace, res)
                          : GIII_ERR_NO_MEM;
        ESP_LOGI(TAG, "install %s %s: %s %s", job->entry.id, job->entry.version, giii_err_name(err),
                 err != GIII_OK ? s_idx->why : "");
    }
    shell_glue_notify(err, job->entry.name[0] ? job->entry.name : job->entry.id);
    if (err == GIII_OK) {
        shell_glue_packages_changed(); /* the page still offering the update shows it is done */
    }
    heap_caps_free(res);
    (void)s_cfg.sysfs->unlink(s_cfg.sysfs->ctx, job->path);
    heap_caps_free(job);
    (void)xSemaphoreGive(s_lock);
}

/*
 * The catalog as the shell sees it, built once per snapshot. Every index lookup walks all
 * shards (read from flash, hashed, parsed); building the i-th entry took 2(i+1) walks, and the
 * Home screen asks for every entry once per installed package and recent app: seconds per
 * rebuild, the OS task starved (task_wdt) and the screen frozen. Callers hold s_lock.
 */
static giii_idx_entry_t *s_cat;
static uint32_t s_cat_n;

static giii_err_t build_catalog(void)
{
    giii_idx_entry_t *all = NULL;
    uint32_t n = 0, next = 0;
    giii_err_t err = GIII_OK;
    for (uint32_t cap = 32;; cap *= 2) {
        heap_caps_free(all);
        all =
            heap_caps_malloc_prefer(cap * sizeof(*all), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
        if (all == NULL) {
            return GIII_ERR_NO_MEM;
        }
        err = giii_index_list(s_idx, -1, 0, all, cap, &n, &next);
        if (err != GIII_OK || next == UINT32_MAX) {
            break;
        }
    }
    /* One entry per package: the version an install would pick (the newest one not revoked;
     * a package whose every version is revoked shows each of them, marked). */
    giii_idx_entry_t *newest =
        heap_caps_malloc_prefer(sizeof(*newest), 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (err == GIII_OK && newest == NULL) {
        err = GIII_ERR_NO_MEM;
    }
    uint32_t shown = 0;
    for (uint32_t k = 0; err == GIII_OK && k < n; k++) {
        giii_err_t f = giii_index_find(s_idx, all[k].id, NULL, newest);
        if (f != GIII_OK && f != GIII_ERR_NOT_FOUND) {
            err = f;
        } else if (f == GIII_ERR_NOT_FOUND || strcmp(newest->version, all[k].version) == 0) {
            all[shown++] = all[k]; /* shown <= k: only entries already looked at are moved over */
        }
    }
    heap_caps_free(newest);
    if (err != GIII_OK) {
        heap_caps_free(all);
        return err;
    }
    heap_caps_free(s_cat);
    s_cat = all;
    s_cat_n = shown;
    s_cat_valid = true;
    ESP_LOGI(TAG, "catalog: %u packages (%u entries)", (unsigned)shown, (unsigned)n);
    return GIII_OK;
}

int store_glue_catalog(uint32_t i, giii_idx_entry_t *out)
{
    if (s_idx == NULL || !s_idx->have_snap) {
        return GIII_ERR_UNAVAILABLE;
    }
    if (xSemaphoreTake(s_lock, 0) != pdTRUE) {
        return GIII_ERR_AGAIN;
    }
    giii_err_t err = s_cat_valid ? GIII_OK : build_catalog();
    if (err == GIII_OK) {
        if (i < s_cat_n) {
            *out = s_cat[i];
        } else {
            err = GIII_ERR_NOT_FOUND;
        }
    }
    (void)xSemaphoreGive(s_lock);
    return err;
}
