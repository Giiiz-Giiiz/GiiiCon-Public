#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "giii/net/esp.h"
#include "lwip/netdb.h"
#include "lwip/sockets.h"

#define SLOTS 10

typedef enum { FREE = 0, RESOLVING, CONNECTING, OPEN, FAILED, CLOSED_PEER } slot_state_t;

typedef struct {
    volatile uint8_t state;
    uint8_t kind;
    int fd;
    uint16_t port;
    char host[254];
    volatile giii_err_t err;
    volatile uint32_t gen; /* a lookup for a closed-and-reused slot must not connect it */
} slot_t;

typedef struct {
    int idx;
    uint32_t gen;
} lookup_t;

static slot_t *s_slots; /* heap: only exists when the network is started */
static QueueHandle_t s_resolve_q;
/* The resolver task publishes results only if the OS task has not closed the slot meanwhile:
 * the generation check and the write happen under this lock. */
static SemaphoreHandle_t s_lock;

static void start_connect(slot_t *s, const struct sockaddr_in *addr, uint32_t gen)
{
    int fd = socket(AF_INET, s->kind == GIII_SOCK_UDP ? SOCK_DGRAM : SOCK_STREAM, 0);
    int r = -1, e = 0;
    if (fd >= 0) {
        (void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
        r = connect(fd, (const struct sockaddr *)addr, sizeof(*addr));
        e = errno;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s->gen != gen) {
        xSemaphoreGive(s_lock);
        if (fd >= 0) {
            close(fd); /* closed while we were connecting (resolver task) */
        }
        return;
    }
    s->fd = fd;
    if (fd < 0) {
        s->err = GIII_ERR_NO_MEM;
        s->state = FAILED;
    } else if (r == 0 || s->kind == GIII_SOCK_UDP) {
        s->state = OPEN;
    } else if (e == EINPROGRESS) {
        s->state = CONNECTING;
    } else {
        s->err = GIII_ERR_IO;
        s->state = FAILED;
    }
    xSemaphoreGive(s_lock);
}

/* Name lookups block, so they run here and never on the OS task. */
static void resolver(void *arg)
{
    (void)arg;
    lookup_t q;
    for (;;) {
        if (xQueueReceive(s_resolve_q, &q, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        slot_t *s = &s_slots[q.idx];
        char host[sizeof(s->host)];
        memcpy(host, s->host, sizeof(host));
        if (s->gen != q.gen || s->state != RESOLVING) {
            continue;
        }
        struct addrinfo hints = {.ai_family = AF_INET};
        struct addrinfo *res = NULL;
        if (getaddrinfo(host, NULL, &hints, &res) != 0 || res == NULL) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            if (s->gen == q.gen && s->state == RESOLVING) {
                s->err = GIII_ERR_NOT_FOUND; /* DNS failed */
                s->state = FAILED;
            }
            xSemaphoreGive(s_lock);
            continue;
        }
        struct sockaddr_in a = *(struct sockaddr_in *)res->ai_addr;
        freeaddrinfo(res);
        a.sin_port = htons(s->port);
        if (s->gen == q.gen && s->state == RESOLVING) {
            start_connect(s, &a, q.gen);
        }
    }
}

static int be_open(void *ctx, uint8_t kind, const char *host, uint16_t port)
{
    (void)ctx;
    if (kind == GIII_SOCK_TLS) {
        return GIII_ERR_UNSUPPORTED;
    }
    for (int i = 0; i < SLOTS; i++) {
        slot_t *s = &s_slots[i];
        if (s->state == FREE) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            uint32_t gen = s->gen + 1;
            memset(s, 0, sizeof(*s));
            s->gen = gen;
            s->fd = -1;
            s->kind = kind;
            s->port = port;
            strncpy(s->host, host, sizeof(s->host) - 1);
            xSemaphoreGive(s_lock);
            struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port)};
            if (inet_pton(AF_INET, host, &a.sin_addr) == 1) {
                start_connect(s, &a, gen);
            } else {
                s->state = RESOLVING;
                lookup_t q = {.idx = i, .gen = gen};
                if (xQueueSend(s_resolve_q, &q, 0) != pdTRUE) {
                    s->state = FREE;
                    return GIII_ERR_BUSY;
                }
            }
            return i;
        }
    }
    return GIII_ERR_QUOTA;
}

static uint8_t be_poll(void *ctx, int id, uint32_t *readable, uint32_t *writable, giii_err_t *err)
{
    (void)ctx;
    slot_t *s = &s_slots[id];
    *readable = 0;
    *writable = 0;
    if (s->state == FAILED) {
        *err = s->err;
        return GIII_SOCK_ST_ERROR;
    }
    if (s->state == RESOLVING || s->fd < 0) {
        return 0;
    }
    fd_set w, r;
    FD_ZERO(&w);
    FD_ZERO(&r);
    FD_SET(s->fd, &w);
    FD_SET(s->fd, &r);
    struct timeval tv = {0, 0};
    if (select(s->fd + 1, &r, &w, NULL, &tv) < 0) {
        *err = GIII_ERR_IO;
        return GIII_SOCK_ST_ERROR;
    }
    if (s->state == CONNECTING && FD_ISSET(s->fd, &w)) {
        int so = 0;
        socklen_t l = sizeof(so);
        getsockopt(s->fd, SOL_SOCKET, SO_ERROR, &so, &l);
        if (so != 0) {
            *err = so == ECONNREFUSED ? GIII_ERR_DENIED : GIII_ERR_IO;
            return GIII_SOCK_ST_ERROR;
        }
        s->state = OPEN;
    }
    if (s->state != OPEN && s->state != CLOSED_PEER) {
        return 0;
    }
    int avail = 0;
    if (ioctl(s->fd, FIONREAD, &avail) == 0 && avail > 0) {
        *readable = (uint32_t)avail;
    } else if (FD_ISSET(s->fd, &r) && s->kind == GIII_SOCK_TCP) {
        s->state = CLOSED_PEER; /* readable with nothing to read: orderly close */
    }
    *writable = FD_ISSET(s->fd, &w) ? 1460 : 0;
    return (uint8_t)(GIII_SOCK_ST_CONNECTED | (s->state == CLOSED_PEER ? GIII_SOCK_ST_CLOSED : 0));
}

static int32_t be_send(void *ctx, int id, const void *data, size_t len)
{
    (void)ctx;
    int r = send(s_slots[id].fd, data, len, MSG_DONTWAIT);
    if (r < 0) {
        return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : GIII_ERR_IO;
    }
    return r;
}

static int32_t be_recv(void *ctx, int id, void *buf, size_t cap)
{
    (void)ctx;
    int r = recv(s_slots[id].fd, buf, cap, MSG_DONTWAIT);
    if (r < 0) {
        return errno == EAGAIN || errno == EWOULDBLOCK ? 0 : GIII_ERR_IO;
    }
    return r;
}

static void be_close(void *ctx, int id)
{
    (void)ctx;
    slot_t *s = &s_slots[id];
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int fd = s->fd;
    s->fd = -1;
    s->gen++;
    s->state = FREE; /* a lookup still running finds the slot free and drops its result */
    xSemaphoreGive(s_lock);
    if (fd >= 0) {
        close(fd);
    }
}

giii_err_t giii_sock_esp_backend(giii_sock_backend_t *out)
{
    s_slots = calloc(SLOTS, sizeof(slot_t));
    s_resolve_q = xQueueCreate(SLOTS, sizeof(lookup_t));
    s_lock = xSemaphoreCreateMutex();
    if (s_slots == NULL || s_lock == NULL) {
        return GIII_ERR_NO_MEM;
    }
    if (s_resolve_q == NULL ||
        xTaskCreate(resolver, "giii.dns", 4096, NULL, tskIDLE_PRIORITY + 2, NULL) != pdPASS) {
        return GIII_ERR_NO_MEM;
    }
    *out = (giii_sock_backend_t){.open = be_open,
                                 .poll = be_poll,
                                 .send = be_send,
                                 .recv = be_recv,
                                 .close = be_close,
                                 .max_sockets = SLOTS,
                                 .tls = false};
    return GIII_OK;
}
