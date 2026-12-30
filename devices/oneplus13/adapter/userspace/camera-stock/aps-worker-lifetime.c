// SPDX-License-Identifier: MIT
// Bounded, same-firmware APS diagnostic. Observe the genuine ODNN worker
// routines without changing their arguments, scheduling or return values.
// APS's uninit/destroy commands only enqueue cleanup; process exit must wait.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "aps-worker-fds.h"

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static int (*create_thread)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
static unsigned started[2], finished[2];
static bool failed;

static void resolve(void)
{
    create_thread = dlsym(RTLD_NEXT, "pthread_create");
}

struct observed_thread {
    void *(*routine)(void *);
    void *argument;
    unsigned kind;
};

static void *observe(void *argument)
{
    struct observed_thread task = *(struct observed_thread *)argument;
    free(argument);
    void *result = task.routine(task.argument);
    pthread_mutex_lock(&lock);
    ++finished[task.kind];
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
    return result;
}

int pthread_create(pthread_t *thread, const pthread_attr_t *attributes,
                   void *(*routine)(void *), void *argument)
{
    pthread_once(&once, resolve);
    if (!create_thread) return ENOSYS;
    Dl_info info = {0};
    int kind = -1;
    if (dladdr((void *)routine, &info) && info.dli_fname && info.dli_sname &&
        !strcmp(info.dli_fname, "/odm/lib64/libAlgoProcess.so")) {
        if (!strcmp(info.dli_sname, "_ZN4ODNN8ODNNLoad10initThreadEPv")) kind = 0;
        if (!strcmp(info.dli_sname, "_ZN4ODNN8ODNNLoad12unLoadThreadEPv")) kind = 1;
    }
    if (kind < 0) return create_thread(thread, attributes, routine, argument);
    struct observed_thread *task = malloc(sizeof(*task));
    if (!task) return ENOMEM;
    *task = (struct observed_thread){routine, argument, (unsigned)kind};
    pthread_mutex_lock(&lock);
    ++started[kind];
    fprintf(stderr, "APS lifetime: observed ODNN %s thread\n", kind ? "unload" : "init");
    pthread_mutex_unlock(&lock);
    int rc = create_thread(thread, attributes, observe, task);
    if (rc) {
        free(task);
        pthread_mutex_lock(&lock);
        failed = true;
        pthread_cond_broadcast(&changed);
        pthread_mutex_unlock(&lock);
    }
    return rc;
}

// Require the diagnostic's observed unload count (init may be synchronous).
// Zero open descriptors before queued initialization starts is NOT success.
int aps_worker_await_odnn(unsigned expected_unloads, unsigned timeout_ms)
{
    if (!expected_unloads || expected_unloads > 8 || timeout_ms == 0 || timeout_ms > 30000) return EINVAL;
    struct timespec deadline;
    if (clock_gettime(CLOCK_MONOTONIC, &deadline)) return errno;
    deadline.tv_sec += timeout_ms / 1000;
    deadline.tv_nsec += (long)(timeout_ms % 1000) * 1000000;
    if (deadline.tv_nsec >= 1000000000) { ++deadline.tv_sec; deadline.tv_nsec -= 1000000000; }
    int rc = 0;
    pthread_mutex_lock(&lock);
    while (!failed && !rc && !(finished[0] == started[0] && started[1] == expected_unloads &&
                               finished[1] == expected_unloads)) {
        if (started[1] > expected_unloads) { rc = EPROTO; break; }
        rc = pthread_cond_clockwait(&changed, &lock, CLOCK_MONOTONIC, &deadline);
    }
    if (failed) rc = EIO;
    fprintf(stderr, "APS lifetime: init=%u/%u unload=%u/%u wait=%d\n",
            finished[0], started[0], finished[1], started[1], rc);
    pthread_mutex_unlock(&lock);
    if (!rc) {
        // Capture algorithms can retain resources until stock's delayed-uninit
        // timer fires. Wait for actual release, bounded by the same deadline.
        while ((rc = check_cdsp_closed()) == EBUSY) {
            struct timespec now;
            if (clock_gettime(CLOCK_MONOTONIC, &now)) { rc = errno; break; }
            if (now.tv_sec > deadline.tv_sec || (now.tv_sec == deadline.tv_sec &&
                now.tv_nsec >= deadline.tv_nsec)) { rc = ETIMEDOUT; break; }
            struct timespec interval = {0, 20000000};
            nanosleep(&interval, NULL);
        }
        if (!rc) {
            pthread_mutex_lock(&lock);
            if (failed || started[0] != finished[0] || started[1] != expected_unloads ||
                finished[1] != expected_unloads) rc = EPROTO;
            pthread_mutex_unlock(&lock);
        }
        fprintf(stderr, "APS lifetime: CDSP descriptors closed=%s wait=%d\n", rc ? "no" : "yes", rc);
    }
    return rc;
}
