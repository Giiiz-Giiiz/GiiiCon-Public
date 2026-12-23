/*
 * Replaces third_party/wamr/core/shared/platform/esp-idf/espidf_thread.c (#9).
 *
 * WAMR's version identifies the current thread with pthread_self(), which
 * ESP-IDF asserts on for tasks not created through pthread, and GiiiCon runs
 * apps on the OS task (an ordinary FreeRTOS task). Threads are not used
 * (WASM_ENABLE_THREAD_MGR=0): only identity, mutexes, condition variables and
 * rwlocks are needed, and those pthread calls work from any task.
 */
#include <errno.h>
#include <sys/time.h>
#include <time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "platform_api_extension.h"
#include "platform_api_vmcore.h"

korp_tid os_self_thread(void)
{
    return (korp_tid)(uintptr_t)xTaskGetCurrentTaskHandle();
}

int os_mutex_init(korp_mutex *mutex)
{
    return pthread_mutex_init(mutex, NULL);
}

int os_recursive_mutex_init(korp_mutex *mutex)
{
    pthread_mutexattr_t attr;
    if (pthread_mutexattr_init(&attr) != 0) {
        return BHT_ERROR;
    }
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    int ret = pthread_mutex_init(mutex, &attr);
    pthread_mutexattr_destroy(&attr);
    return ret == 0 ? BHT_OK : BHT_ERROR;
}

int os_mutex_destroy(korp_mutex *mutex)
{
    return pthread_mutex_destroy(mutex);
}

int os_mutex_lock(korp_mutex *mutex)
{
    return pthread_mutex_lock(mutex);
}

int os_mutex_unlock(korp_mutex *mutex)
{
    return pthread_mutex_unlock(mutex);
}

int os_thread_create_with_prio(korp_tid *tid, thread_start_routine_t start, void *arg,
                               unsigned int stack_size, int prio)
{
    (void)tid;
    (void)start;
    (void)arg;
    (void)stack_size;
    (void)prio;
    return BHT_ERROR; /* no WASM threads in this build */
}

int os_thread_create(korp_tid *tid, thread_start_routine_t start, void *arg,
                     unsigned int stack_size)
{
    return os_thread_create_with_prio(tid, start, arg, stack_size, 0);
}

int os_thread_join(korp_tid thread, void **retval)
{
    (void)thread;
    (void)retval;
    return BHT_ERROR;
}

int os_thread_detach(korp_tid tid)
{
    (void)tid;
    return BHT_OK;
}

void os_thread_exit(void *retval)
{
    (void)retval;
}

int os_cond_init(korp_cond *cond)
{
    return pthread_cond_init(cond, NULL);
}

int os_cond_destroy(korp_cond *cond)
{
    return pthread_cond_destroy(cond);
}

int os_cond_wait(korp_cond *cond, korp_mutex *mutex)
{
    return pthread_cond_wait(cond, mutex);
}

int os_cond_reltimedwait(korp_cond *cond, korp_mutex *mutex, uint64 useconds)
{
    if (useconds == BHT_WAIT_FOREVER) {
        return pthread_cond_wait(cond, mutex);
    }
    struct timeval tv;
    gettimeofday(&tv, NULL);
    uint64 ns = (uint64)tv.tv_usec * 1000u + (useconds % 1000000u) * 1000u;
    struct timespec ts = {.tv_sec = tv.tv_sec + (time_t)(useconds / 1000000u + ns / 1000000000u),
                          .tv_nsec = (long)(ns % 1000000000u)};
    int ret = pthread_cond_timedwait(cond, mutex, &ts);
    return ret == 0 || ret == ETIMEDOUT ? BHT_OK : BHT_ERROR;
}

int os_cond_signal(korp_cond *cond)
{
    return pthread_cond_signal(cond);
}

int os_cond_broadcast(korp_cond *cond)
{
    return pthread_cond_broadcast(cond);
}

int os_rwlock_init(korp_rwlock *lock)
{
    return pthread_rwlock_init(lock, NULL) == 0 ? BHT_OK : BHT_ERROR;
}

int os_rwlock_rdlock(korp_rwlock *lock)
{
    return pthread_rwlock_rdlock(lock) == 0 ? BHT_OK : BHT_ERROR;
}

int os_rwlock_wrlock(korp_rwlock *lock)
{
    return pthread_rwlock_wrlock(lock) == 0 ? BHT_OK : BHT_ERROR;
}

int os_rwlock_unlock(korp_rwlock *lock)
{
    return pthread_rwlock_unlock(lock) == 0 ? BHT_OK : BHT_ERROR;
}

int os_rwlock_destroy(korp_rwlock *lock)
{
    return pthread_rwlock_destroy(lock) == 0 ? BHT_OK : BHT_ERROR;
}
