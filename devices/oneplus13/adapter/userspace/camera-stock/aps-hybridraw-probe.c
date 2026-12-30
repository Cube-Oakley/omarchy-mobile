// SPDX-License-Identifier: MIT
// Lab-only probe for feature 64's black bands (docs/camera-algorithms.md,
// "Feature 64's bands"): preloaded into the APS worker (APS_HR_HOOK=1 with
// the build at /data/local/omarchy-aps/hrhook/hrhook.so), it replaces
// libOPAlgoCamHybridRaw.so's PLT calls of DequantizationInOriRectHard::process
// and HwImageBuffer::lock/unlock (the library's own functions are reached at
// their offsets in the build with SHA-256 38432158ef22cc24...). It logs the
// rectangle each EV0 patch is dequantized from, the destination buffer
// (size, format, dma-buf heap), which destination rows are zero when locked
// and before unlock, and keeps a mapping of each buffer to report any later
// change (every 5 ms for 30 s). Build:
//   $NDK/bin/clang --target=aarch64-linux-android34 --sysroot=$NDK/sysroot \
//       -std=gnu11 -O2 -fPIC -shared aps-hybridraw-probe.c -o hrhook.so -ldl
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

// Rows of a W-pixel RGBA16F image (STRIDE in halfs) whose colour is all zero:
// "first-last" runs in TEXT. Returns the number of runs.
static int zeroRuns(const uint16_t *image, int w, int h, int stride, char *text, size_t size)
{
    int first = -1, runs = 0;
    size_t used = 0;
    text[0] = 0;
    for (int y = 0; image && y <= h; ++y) {
        int zero = y < h;
        for (int x = 0; zero && x < w * 4; ++x) if (x % 4 != 3 && image[(size_t)y * stride + x]) zero = 0;
        if (zero && first < 0) first = y;
        if (!zero && first >= 0) {
            if (used < size - 24) used += (size_t)snprintf(text + used, size - used, " %d-%d", first, y - 1);
            first = -1; ++runs;
        }
    }
    return runs;
}

struct kept { int fd, w, h, stride, patch; void *map; size_t length; char last[256]; };
static struct kept keptBuffers[16];
static int keptNext;
static pthread_mutex_t keptLock = PTHREAD_MUTEX_INITIALIZER;

static void rescan(const char *when)
{
    pthread_mutex_lock(&keptLock);
    for (int i = 0; i < 16; ++i) {
        struct kept *k = &keptBuffers[i];
        if (!k->map) continue;
        char text[256];
        const int runs = zeroRuns(k->map, k->w, k->h, k->stride, text, sizeof(text));
        if (strcmp(text, k->last)) {
            fprintf(stderr, "HRHOOK patch %d (fd %d) %s: %d zero runs%s\n", k->patch, k->fd, when, runs, text);
            snprintf(k->last, sizeof(k->last), "%s", text);
        }
    }
    pthread_mutex_unlock(&keptLock);
}

static void keep(int fd, int w, int h, int stride, int patch)
{
    const size_t length = (size_t)stride * 2 * h;
    const int copy = fcntl(fd, F_DUPFD_CLOEXEC, 100);
    if (copy < 0) return;
    void *map = mmap(NULL, length, PROT_READ, MAP_SHARED, copy, 0);
    if (map == MAP_FAILED) { close(copy); return; }
    pthread_mutex_lock(&keptLock);
    struct kept *k = &keptBuffers[keptNext++ % 16];
    if (k->map) { munmap(k->map, k->length); close(k->fd); }
    *k = (struct kept){ copy, w, h, stride, patch, map, length, "" };
    pthread_mutex_unlock(&keptLock);
}

static void *watcher(void *unused)
{
    (void)unused;
    for (int i = 0; i < 6000; ++i) { usleep(5000); rescan("later"); }
    return NULL;
}

static void startWatcher(void)
{
    pthread_t thread;
    if (!pthread_create(&thread, NULL, watcher, NULL)) pthread_detach(thread);
}

static uintptr_t base;
static int find(struct dl_phdr_info *info, size_t size, void *data)
{
    (void)size; (void)data;
    if (info->dlpi_name && strstr(info->dlpi_name, "libOPAlgoCamHybridRaw.so")) { base = info->dlpi_addr; return 1; }
    return 0;
}
static void *own(uintptr_t offset) { if (!base) dl_iterate_phdr(find, NULL); return base ? (void *)(base + offset) : NULL; }

// DequantizationInOriRectHard::process's parameters (ints): [3] width,
// [4] height, [5] destination stride in halfs (RGBA16F), [6] x0, [7] y0 in
// the model's output, [2] its stride.
static __thread const int *params;
static __thread void *planes;	// the lock's BufferPlanes: +0x18 the data
static int calls;

typedef int (*process_t)(void *, void *, void *);
int _ZN27DequantizationInOriRectHard7processEPvS0_(void *self, void *in, void *p)
{
    const int *q = p;
    const int n = __atomic_fetch_add(&calls, 1, __ATOMIC_RELAXED);
    if (n < 64)
        fprintf(stderr, "HRHOOK dequant %d: s1 %d, s0 %d, w %d, h %d, dstride %d, x0 %d, y0 %d, mode %d flags %d\n",
                n, q[0], q[2], q[3], q[4], q[5], q[6], q[7], q[0x58 / 4], q[0x50 / 4]);
    // A marker for a GPU capture started from outside (hrhook/first-dequant).
    if (n == 0) {
        const int marker = open("/data/local/omarchy-aps/hrhook/first-dequant", O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
        if (marker >= 0) close(marker);
    }
    params = p;
    const int r = ((process_t)own(0x671964))(self, in, p);
    params = NULL;
    return r;
}

typedef long (*lock_t)(void *, unsigned long, void *);
typedef int (*get_t)(void *);
long _ZN13HwImageBuffer4lockEmP12BufferPlanes(void *self, unsigned long usage, void *out)
{
    const long r = ((lock_t)own(0x6ea574))(self, usage, out);
    if (!params) return r;
    planes = out;
    const int fd = ((get_t)own(0x6ea614))(self);
    char text[256];
    zeroRuns(*(uint16_t **)((char *)out + 0x18), params[3], params[4], params[5], text, sizeof(text));
    fprintf(stderr, "HRHOOK lock fd %d: zero runs before writing%s\n", fd, text);
    static int logged;
    if (__atomic_fetch_add(&logged, 1, __ATOMIC_RELAXED) < 4) {
        char path[64], info[512] = "";
        snprintf(path, sizeof(path), "/proc/self/fdinfo/%d", fd);
        FILE *f = fopen(path, "re");
        if (f) { size_t n = fread(info, 1, sizeof(info) - 1, f); info[n] = 0; fclose(f); }
        for (char *c = info; *c; ++c) if (*c == '\n') *c = ' ';
        fprintf(stderr, "HRHOOK buffer %dx%d stride %d format %#x fd %d usage %#lx: %s\n",
                ((get_t)own(0x6ea5ec))(self), ((get_t)own(0x6ea5f4))(self), ((get_t)own(0x6ea5fc))(self),
                ((get_t)own(0x6ea604))(self), fd, usage, info);
    }
    return r;
}

typedef long (*unlock_t)(void *);
long _ZN13HwImageBuffer6unlockEv(void *self)
{
    const unlock_t next = (unlock_t)own(0x6ea57c);
    if (!params || !planes) return next(self);
    const int w = params[3], h = params[4], stride = params[5];
    char text[256];
    const int runs = zeroRuns(*(uint16_t **)((char *)planes + 0x18), w, h, stride, text, sizeof(text));
    fprintf(stderr, "HRHOOK dequant rows %dx%d: %d zero runs before unlock%s\n", w, h, runs, text);
    planes = NULL;
    const long r = next(self);
    static int patch;
    keep(((get_t)own(0x6ea614))(self), w, h, stride, __atomic_fetch_add(&patch, 1, __ATOMIC_RELAXED));
    static pthread_once_t started = PTHREAD_ONCE_INIT;
    pthread_once(&started, startWatcher);
    rescan("at unlock");
    return r;
}
