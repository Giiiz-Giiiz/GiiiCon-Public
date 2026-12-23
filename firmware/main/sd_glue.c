#include "sd_glue.h"
#include "diskio_impl.h"
#include "diskio_sdmmc.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "ff.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "giii/hal/sd.h"
#include "giii/hal/spi.h"
#include "giii/usb/esp.h"
#include "sdmmc_cmd.h"
#include <string.h>

/* FAT directory callbacks can reenter the guarded filesystem (backup/du). */
#define sd_lock_take(lock, ticks) xSemaphoreTakeRecursive((lock), (ticks))
#define sd_lock_give(lock) xSemaphoreGiveRecursive((lock))

static SemaphoreHandle_t s_lock;
static giii_storage_t *s_storage;
static giii_sd_t s_sd;
static sdmmc_card_t *s_card;
static sdspi_dev_handle_t s_device;
static bool s_device_ok, s_fat_mounted;
static bool s_raw_allowed; /* protected by s_lock; independent of lifecycle transitions */
static bool s_fs_blocked;
static unsigned s_open_files;
static BYTE s_drive = 0xff;
static FATFS *s_fat;
static giii_fs_t s_raw, s_fs;
static volatile giii_err_t s_fault;
static int64_t s_poll_us, s_active_until;

static giii_err_t record(giii_err_t err)
{
    s_active_until = esp_timer_get_time() + 200000;
    if (err == GIII_ERR_IO || err == GIII_ERR_UNAVAILABLE || err == GIII_ERR_TIMEOUT)
        s_fault = err;
    return err;
}
/* Every VFS user, not only service handles, loses access during USB ownership. */
static giii_err_t access_fs(bool write)
{
    if (sd_lock_take(s_lock, pdMS_TO_TICKS(1000)) != pdTRUE)
        return GIII_ERR_TIMEOUT;
    giii_err_t err = GIII_OK;
    if (!s_fat_mounted || s_fs_blocked)
        err = s_sd.state == GIII_SD_EXPORTED ? GIII_ERR_BUSY : GIII_ERR_UNAVAILABLE;
    else if (write && s_sd.readonly)
        err = GIII_ERR_DENIED;
    if (err != GIII_OK)
        sd_lock_give(s_lock);
    return err;
}
static giii_err_t fs_result(giii_err_t err)
{
    sd_lock_give(s_lock);
    return record(err);
}
static int fs_open(void *ctx, const char *p, uint32_t f)
{
    (void)ctx;
    giii_err_t e = access_fs((f & (GIII_FS_WRITE | GIII_FS_CREATE | GIII_FS_TRUNCATE)) != 0);
    if (e != GIII_OK)
        return e;
    int fd = s_raw.open(s_raw.ctx, p, f);
    if (fd >= 0)
        s_open_files++;
    return fs_result((giii_err_t)fd);
}
static long fs_read(void *ctx, int fd, void *b, size_t n)
{
    (void)ctx;
    giii_err_t e = access_fs(false);
    if (e != GIII_OK)
        return e;
    long r = s_raw.read(s_raw.ctx, fd, b, n);
    (void)fs_result(r < 0 ? (giii_err_t)r : GIII_OK);
    return r;
}
static long fs_write(void *ctx, int fd, const void *b, size_t n)
{
    (void)ctx;
    giii_err_t e = access_fs(true);
    if (e != GIII_OK)
        return e;
    long r = s_raw.write(s_raw.ctx, fd, b, n);
    (void)fs_result(r < 0 ? (giii_err_t)r : GIII_OK);
    return r;
}
#define FD_OP(name, args, call, wr)                                                                \
    static giii_err_t fs_##name args                                                               \
    {                                                                                              \
        (void)ctx;                                                                                 \
        giii_err_t e = access_fs(wr);                                                              \
        return e == GIII_OK ? fs_result(s_raw.name call) : e;                                      \
    }
FD_OP(seek, (void *ctx, int fd, uint64_t off), (s_raw.ctx, fd, off), false)
FD_OP(sync, (void *ctx, int fd), (s_raw.ctx, fd), false)
FD_OP(rename, (void *ctx, const char *a, const char *b), (s_raw.ctx, a, b), true)
FD_OP(unlink, (void *ctx, const char *p), (s_raw.ctx, p), true)
FD_OP(mkdir, (void *ctx, const char *p), (s_raw.ctx, p), true)
FD_OP(rmdir, (void *ctx, const char *p), (s_raw.ctx, p), true)
FD_OP(stat, (void *ctx, const char *p, giii_fs_stat_t *out), (s_raw.ctx, p, out), false)
FD_OP(list, (void *ctx, const char *p, giii_fs_list_fn fn, void *arg), (s_raw.ctx, p, fn, arg),
      false)
FD_OP(space, (void *ctx, uint64_t *f, uint64_t *t), (s_raw.ctx, f, t), false)
#undef FD_OP
static giii_err_t fs_close(void *ctx, int fd)
{
    (void)ctx;
    if (sd_lock_take(s_lock, pdMS_TO_TICKS(1000)) != pdTRUE)
        return GIII_ERR_TIMEOUT;
    if (!s_fat_mounted) {
        sd_lock_give(s_lock);
        return GIII_ERR_UNAVAILABLE;
    }
    giii_err_t err = s_raw.close(s_raw.ctx, fd);
    if (err == GIII_OK && s_open_files > 0)
        s_open_files--;
    return fs_result(err);
}

static giii_err_t card_init(void)
{
    if (s_card != NULL)
        return GIII_OK;
    if (giii_hal_spi2_init() != GIII_OK)
        return GIII_ERR_IO;
    /* Both CS must be idle before issuing SD startup clocks. HAL initialized
     * LCD first; spi_master owns all subsequent LCD/SD transactions. */
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.command_timeout_ms = 1000;
    host.max_freq_khz = 10000; /* conservative until shared-bus hardware measurements */
    sdspi_device_config_t dev = SDSPI_DEVICE_CONFIG_DEFAULT();
    dev.host_id = SPI2_HOST;
    dev.gpio_cs = 4;
    if (sdspi_host_init() != ESP_OK || sdspi_host_init_device(&dev, &s_device) != ESP_OK)
        return GIII_ERR_UNAVAILABLE;
    s_device_ok = true;
    s_card = heap_caps_calloc(1, sizeof(*s_card), MALLOC_CAP_INTERNAL);
    if (s_card == NULL) {
        (void)sdspi_host_remove_device(s_device);
        s_device_ok = false;
        return GIII_ERR_NO_MEM;
    }
    host.slot = (int)s_device;
    esp_err_t e = sdmmc_card_init(&host, s_card);
    if (e != ESP_OK) {
        heap_caps_free(s_card);
        s_card = NULL;
        (void)sdspi_host_remove_device(s_device);
        s_device_ok = false;
        return GIII_ERR_UNAVAILABLE;
    }
    return GIII_OK;
}
/* CoreS3 has no write-protect GPIO; IDF's decoded CSD omits protection bits.
 * Read raw CSD via a bounded SPI CMD9 so protected media can mount read-only. */
static giii_err_t card_protected(bool *readonly)
{
    uint32_t csd_words[4];
    uint8_t *csd = (uint8_t *)csd_words;
    sdmmc_command_t cmd = {.opcode = 9,
                           .arg = 0,
                           .flags = SCF_CMD_ADTC | SCF_RSP_R1 | SCF_CMD_READ,
                           .data = csd,
                           .datalen = sizeof(csd_words),
                           .timeout_ms = 1000};
    if (s_card->host.do_transaction(s_card->host.slot, &cmd) != ESP_OK || cmd.error != ESP_OK)
        return GIII_ERR_IO;
    *readonly = (csd[14] & 0x30) != 0; /* CSD bits 13/12: permanent/temporary protect */
    return GIII_OK;
}
static giii_err_t unmount_card(void *ctx);
static giii_err_t mount_card(void *ctx, bool *readonly)
{
    (void)ctx;
    giii_err_t e = card_init();
    if (e != GIII_OK)
        return e;
    if (s_fs_blocked && s_fat_mounted) {
        e = unmount_card(NULL);
        if (e != GIII_OK)
            return e;
    }
    e = card_protected(readonly);
    if (e != GIII_OK)
        return e;
    s_sd.readonly = *readonly;
    if (!s_fat_mounted) {
        if (ff_diskio_get_drive(&s_drive) != ESP_OK)
            return GIII_ERR_IO;
        ff_diskio_register_sdmmc(s_drive, s_card);
        char drv[3] = {(char)('0' + s_drive), ':', 0};
        esp_vfs_fat_conf_t cfg = {.base_path = "/sd", .fat_drive = drv, .max_files = 24};
        if (esp_vfs_fat_register_cfg(&cfg, &s_fat) != ESP_OK) {
            ff_diskio_unregister(s_drive);
            return GIII_ERR_IO;
        }
        FRESULT fr = f_mount(s_fat, drv, 1);
        if (fr != FR_OK) {
            (void)esp_vfs_fat_unregister_path("/sd");
            ff_diskio_unregister(s_drive);
            return fr == FR_NO_FILESYSTEM ? GIII_ERR_CORRUPT : GIII_ERR_IO;
        }
        s_fat_mounted = true;
    }
    s_fs_blocked = false;
    e = *readonly ? giii_storage_mount_readonly(s_storage, &s_fs)
                  : giii_storage_mount(s_storage, &s_fs, NULL);
    if (e != GIII_OK) {
        s_fs_blocked = true;
        (void)unmount_card(NULL);
    }
    return e;
}
static giii_err_t unmount_card(void *ctx)
{
    (void)ctx;
    if (!s_fat_mounted)
        return GIII_OK;
    if (sd_lock_take(s_lock, pdMS_TO_TICKS(1000)) != pdTRUE)
        return GIII_ERR_TIMEOUT;
    /* Store/CDC users outside storage service must close before raw ownership.
     * A refused detach keeps the FAT/card alive and never exposes it. */
    if (s_open_files != 0) {
        sd_lock_give(s_lock);
        return GIII_ERR_BUSY;
    }
    char drv[3] = {(char)('0' + s_drive), ':', 0};
    if (f_mount(NULL, drv, 0) != FR_OK) {
        sd_lock_give(s_lock);
        return GIII_ERR_IO;
    }
    if (esp_vfs_fat_unregister_path("/sd") != ESP_OK) {
        sd_lock_give(s_lock);
        return GIII_ERR_IO;
    }
    ff_diskio_unregister(s_drive);
    s_fat_mounted = false;
    sd_lock_give(s_lock);
    return GIII_OK;
}
/* Owner-requested erase of a detached card: one MBR partition, FAT32 (exFAT if enabled). */
static giii_err_t format_card(void *ctx)
{
    (void)ctx;
    giii_err_t e = card_init();
    if (e != GIII_OK)
        return e;
    bool readonly = false;
    e = card_protected(&readonly);
    if (e != GIII_OK)
        return e;
    if (readonly)
        return GIII_ERR_DENIED;
    if (s_fat_mounted)
        return GIII_ERR_STATE;
    if (sd_lock_take(s_lock, pdMS_TO_TICKS(1000)) != pdTRUE)
        return GIII_ERR_TIMEOUT;
    BYTE drive = 0xff;
    if (ff_diskio_get_drive(&drive) != ESP_OK) {
        sd_lock_give(s_lock);
        return GIII_ERR_IO;
    }
    ff_diskio_register_sdmmc(drive, s_card);
    char drv[3] = {(char)('0' + drive), ':', 0};
    void *work = heap_caps_malloc(FF_MAX_SS * 8, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    MKFS_PARM opt = {.fmt = FM_ANY, .au_size = 0}; /* FatFs picks the cluster size */
    FRESULT fr = work != NULL ? f_mkfs(drv, &opt, work, FF_MAX_SS * 8) : FR_NOT_ENOUGH_CORE;
    heap_caps_free(work);
    ff_diskio_unregister(drive);
    sd_lock_give(s_lock);
    ESP_LOGI("giii.sd", "format: %d", (int)fr);
    return record(fr == FR_OK ? GIII_OK : fr == FR_NOT_ENOUGH_CORE ? GIII_ERR_NO_MEM : GIII_ERR_IO);
}
static void invalidate(void *ctx)
{
    (void)ctx;
    giii_storage_unmount(s_storage);
    s_fs_blocked = true;
}
/* Sector RMW covers TinyUSB callbacks that split a 512-byte sector. */
static giii_err_t sector_io(uint64_t off, void *buf, size_t len, bool write)
{
    if (sd_lock_take(s_lock, pdMS_TO_TICKS(1000)) != pdTRUE)
        return GIII_ERR_TIMEOUT;
    if (s_card == NULL || !s_raw_allowed) {
        sd_lock_give(s_lock);
        return GIII_ERR_UNAVAILABLE;
    }
    uint8_t *scratch = heap_caps_malloc(512, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (scratch == NULL) {
        sd_lock_give(s_lock);
        return GIII_ERR_NO_MEM;
    }
    giii_err_t err = GIII_OK;
    while (len && err == GIII_OK) {
        size_t sector = (size_t)(off / 512), pos = (size_t)(off % 512), n = 512 - pos;
        if (n > len)
            n = len;
        if (sdmmc_read_sectors(s_card, scratch, sector, 1) != ESP_OK) {
            err = GIII_ERR_IO;
            break;
        }
        if (write) {
            memcpy(scratch + pos, buf, n);
            if (sdmmc_write_sectors(s_card, scratch, sector, 1) != ESP_OK) {
                err = GIII_ERR_IO;
                break;
            }
        } else
            memcpy(buf, scratch + pos, n);
        off += n;
        buf = (uint8_t *)buf + n;
        len -= n;
    }
    heap_caps_free(scratch);
    sd_lock_give(s_lock);
    return record(err);
}
static giii_err_t read_media(void *ctx, uint64_t off, void *buf, size_t len)
{
    (void)ctx;
    return sector_io(off, buf, len, false);
}
static giii_err_t write_media(void *ctx, uint64_t off, const void *buf, size_t len)
{
    (void)ctx;
    return s_sd.readonly ? GIII_ERR_DENIED : sector_io(off, (void *)buf, len, true);
}
static giii_err_t expose(void *ctx, bool on)
{
    (void)ctx;
    if (on) {
        if (s_card == NULL || s_fat_mounted)
            return GIII_ERR_STATE;
        giii_usb_esp_media_t m = {.blocks = s_card->csd.capacity,
                                  .block_size = 512,
                                  .readonly = s_sd.readonly,
                                  .read = read_media,
                                  .write = write_media};
        giii_err_t e = giii_usb_esp_msc_media(&m);
        if (e != GIII_OK)
            return e;
        if (sd_lock_take(s_lock, pdMS_TO_TICKS(1000)) != pdTRUE)
            return GIII_ERR_TIMEOUT;
        s_raw_allowed = true;
        sd_lock_give(s_lock);
    }
    giii_err_t e = giii_usb_esp_msc_expose(on);
    if (e == GIII_OK && !on) {
        if (sd_lock_take(s_lock, pdMS_TO_TICKS(1000)) != pdTRUE)
            return GIII_ERR_TIMEOUT;
        s_raw_allowed = false; /* queued callbacks cannot resume raw I/O after detach */
        (void)giii_usb_esp_msc_media(NULL);
        sd_lock_give(s_lock);
    }
    return e;
}
void sd_glue_start(giii_storage_t *storage)
{
    if (storage == NULL)
        return;
    s_storage = storage;
    s_lock = xSemaphoreCreateRecursiveMutex();
    if (s_lock == NULL) {
        s_storage = NULL;
        return;
    }
    giii_fs_posix_init(&s_raw, "/sd");
    s_fs = (giii_fs_t){.open = fs_open,
                       .read = fs_read,
                       .write = fs_write,
                       .seek = fs_seek,
                       .sync = fs_sync,
                       .close = fs_close,
                       .rename = fs_rename,
                       .unlink = fs_unlink,
                       .mkdir = fs_mkdir,
                       .rmdir = fs_rmdir,
                       .stat = fs_stat,
                       .list = fs_list,
                       .space = fs_space};
    giii_sd_ops_t ops = {.mount = mount_card,
                         .unmount = unmount_card,
                         .expose = expose,
                         .invalidate = invalidate,
                         .format = format_card};
    giii_sd_init(&s_sd, &ops);
    giii_err_t e = giii_sd_mount(&s_sd);
    ESP_LOGI("giii.sd", "mount: %s (no automatic format)", giii_err_name(e));
}
void sd_glue_poll(int64_t now_us)
{
    if (s_storage == NULL)
        return;
    if (s_fault != GIII_OK) {
        giii_err_t e = s_fault;
        s_fault = GIII_OK;
        if (giii_sd_fault(&s_sd, e) != GIII_OK) {
            s_fault = e;
            return;
        }
        if (s_device_ok) {
            (void)sdspi_host_remove_device(s_device);
            s_device_ok = false;
        }
        heap_caps_free(s_card);
        s_card = NULL;
        return;
    }
    /* CoreS3 has no card detect switch. Bounded status polling and I/O errors
     * detect removal; reinsertion needs an explicit retry, never busy looping. */
    if (s_card != NULL && now_us - s_poll_us >= 1000000) {
        s_poll_us = now_us;
        if (sd_lock_take(s_lock, pdMS_TO_TICKS(1000)) == pdTRUE) {
            if (sdmmc_get_status(s_card) != ESP_OK)
                s_fault = GIII_ERR_UNAVAILABLE;
            sd_lock_give(s_lock);
        }
    }
}
const giii_fs_t *sd_glue_fs(void)
{
    return s_storage != NULL ? &s_fs : NULL;
}
bool sd_glue_present(void)
{
    return s_sd.state == GIII_SD_MOUNTED;
}
bool sd_glue_readonly(void)
{
    return s_sd.readonly;
}
bool sd_glue_busy(void)
{
    return s_card != NULL && esp_timer_get_time() < s_active_until;
}
giii_err_t sd_glue_drive(bool on)
{
    if (s_storage == NULL)
        return GIII_ERR_UNAVAILABLE;
    return on ? giii_sd_export(&s_sd) : giii_sd_finish(&s_sd);
}
bool sd_glue_exported(void)
{
    return s_sd.state == GIII_SD_EXPORTED;
}
giii_err_t sd_glue_format(void)
{
    if (s_storage == NULL)
        return GIII_ERR_UNAVAILABLE;
    return giii_sd_format(&s_sd);
}
giii_err_t sd_glue_retry(void)
{
    if (s_storage == NULL)
        return GIII_ERR_UNAVAILABLE;
    return giii_sd_mount(&s_sd);
}
