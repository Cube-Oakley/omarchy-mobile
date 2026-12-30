/* SPDX-License-Identifier: MIT
 * Isolated diagnostic: the stock legacy MSM backend lacks a translation for
 * WRITEBACK (with or without IOCOHERENT). Use its supported WC path, including the WC
 * mapping returned by the kernel. Never advertise coherent cached memory or
 * report a successful allocation when the real allocator fails.
 * This is an isolated numerical/HDR diagnostic, not a production runtime.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <unwind.h>

static _Noreturn void probe_abort(const char *function, int line)
{
    fprintf(stderr, "GSLDRM fatal invariant: %s:%d\n", function, line);
    abort();
}
#define abort() probe_abort(__func__, __LINE__)

static int (*allocate_original)(unsigned, uint64_t, uint64_t, void *);
static int (*import_original)(int, uintptr_t, uint64_t, uint64_t, unsigned, void *, unsigned);
static int fix_wait;
static int sync_submit;
/* APS_DRM_COHERENT=1: write-back (and IO-coherent) requests become
 * MSM_BO_CACHED_COHERENT, which the A830 supports, instead of WC: the CPU
 * mapping stays cached and the GPU snoops it, as stock's KGSL allocation. */
static int coherent_alloc;
static _Thread_local int coherent_request;
/* The OpenCL bridge brackets the creation of each new IO-coherent import
 * (APS_CL_COHERENT_IMPORT=1); right after its PRIME import, before any GPU
 * mapping, msm-coherent-import makes that GEM handle CACHED_COHERENT. */
static _Thread_local int coherent_import_request, coherent_import_status;
static int coherent_import_device = -1;
__attribute__((visibility("default"))) void aps_gsl_coherent_import(int request) {
    coherent_import_request = request;
    if (request) coherent_import_status = 0;
}
__attribute__((visibility("default"))) int aps_gsl_coherent_import_result(void) {
    return coherent_import_status;
}
/* The OpenCL wrapper lives in another linker namespace: hand it the hooks
 * through the process environment, with a magic value to check. */
static long coherent_hook_magic(void) { return 0x4d4349; }
static int (*ioctl_original)(int, int, ...);
static int (*close_original)(int);
static int (*create_original)(unsigned, unsigned, unsigned *, unsigned);
static int (*destroy_original)(unsigned, unsigned);
static int (*check_original)(unsigned, unsigned, unsigned, unsigned);
static int (*wait_original)(unsigned, unsigned, unsigned, uintptr_t, unsigned);
static int (*read_original)(unsigned, uintptr_t, unsigned, unsigned, unsigned *);
static int (*issue_original)(unsigned, unsigned, void *, unsigned, void *, unsigned, unsigned *, unsigned);
struct context {
    unsigned device, id, queue;
    unsigned timestamp;
    int submitted, issue_failed;
    uint64_t generation;
    int fd;
    struct context *next;
};
static pthread_mutex_t context_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t context_changed = PTHREAD_COND_INITIALIZER;
static uint64_t context_generation;
static struct context *contexts;
struct scope { int valid, fd; unsigned queue, creates; };
static _Thread_local struct scope active;
static _Thread_local struct scope *creating;
struct submission { unsigned count, queue, fence; int fd; };
static _Thread_local struct submission *submitting;

/* Caller holds context_lock. No pointer escapes that lock. */
static struct context *find_context(unsigned device, unsigned id) {
    for (struct context *c = contexts; c; c = c->next)
        if (c->device == device && c->id == id) return c;
    return NULL;
}
static int timestamp_pending(struct context *c, unsigned timestamp) {
    return c && !c->issue_failed && timestamp && timestamp != UINT32_MAX &&
        (!c->submitted || (int32_t)(timestamp - c->timestamp) > 0);
}
/* Stock's completion worker can reach the DRM backend before the submission
 * worker has installed its timestamp-to-fence mapping. Nonblocking checks
 * must say not ready; an infinite wait may sleep until the real issue returns.
 * Never report completion here. The actual stock check/wait still follows. */
static void await_submission(unsigned device, unsigned id, unsigned timestamp) {
    pthread_mutex_lock(&context_lock);
    struct context *c = find_context(device, id);
    uint64_t generation = c ? c->generation : 0;
    if (timestamp_pending(c, timestamp))
        fprintf(stderr, "GSLDRM await-submission device=%u id=%u timestamp=%u tid=%d\n", device, id, timestamp, gettid());
    while (c && c->generation == generation && timestamp_pending(c, timestamp)) {
        if (submitting) {
            fprintf(stderr, "GSLDRM unexpected recursive submission wait\n"); _exit(86);
        }
        if (pthread_cond_wait(&context_changed, &context_lock)) _exit(86);
        c = find_context(device, id);
    }
    pthread_mutex_unlock(&context_lock);
}

static _Unwind_Reason_Code trace_frame(struct _Unwind_Context *frame, void *opaque) {
    unsigned *index = opaque;
    uintptr_t pc = _Unwind_GetIP(frame);
    if (!pc || *index >= 24) return _URC_END_OF_STACK;
    Dl_info info = {0};
    dladdr((void *)pc, &info);
    fprintf(stderr, "GSLDRM wait-frame tid=%d index=%u module=%s offset=%lx\n",
        gettid(), (*index)++, info.dli_fname ? info.dli_fname : "?",
        (unsigned long)(pc - (uintptr_t)info.dli_fbase));
    return _URC_NO_REASON;
}

static struct scope lookup(unsigned device, unsigned id) {
    struct scope found = {0};
    pthread_mutex_lock(&context_lock);
    for (struct context *c = contexts; c; c = c->next)
        if (c->device == device && c->id == id) {
            found.valid = 1; found.fd = c->fd; found.queue = c->queue; break;
        }
    pthread_mutex_unlock(&context_lock);
    return found;
}
static void forget(int fd, unsigned queue, int all) {
    pthread_mutex_lock(&context_lock);
    struct context **link = &contexts;
    while (*link) {
        struct context *c = *link;
        if (c->fd == fd && (all || c->queue == queue)) { *link = c->next; free(c); }
        else link = &c->next;
    }
    pthread_cond_broadcast(&context_changed);
    pthread_mutex_unlock(&context_lock);
}
static int create_context(unsigned device, unsigned type, unsigned *id, unsigned flags) {
    struct scope made = {0}, *previous = creating;
    creating = &made;
    int rc = create_original(device, type, id, flags);
    creating = previous;
    if (!rc) {
        if (!id || !made.valid || made.creates != 1) {
            fprintf(stderr, "GSLDRM unexpected context creation ABI\n"); abort();
        }
        struct context *c = malloc(sizeof(*c));
        if (!c) abort();
        *c = (struct context){ .device = device, .id = *id, .queue = made.queue, .fd = made.fd };
        pthread_mutex_lock(&context_lock);
        c->generation = ++context_generation;
        for (struct context *old = contexts; old; old = old->next)
            if (old->device == device && old->id == *id) abort();
        c->next = contexts; contexts = c;
        pthread_mutex_unlock(&context_lock);
        fprintf(stderr, "GSLDRM context device=%u id=%u fd=%d queue=%u\n", device, *id, made.fd, made.queue);
    }
    return rc;
}
static int destroy_context(unsigned device, unsigned id) {
    struct scope previous = active;
    active = lookup(device, id);
    int rc = destroy_original(device, id);
    active = previous;
    return rc;
}
static int check_timestamp(unsigned device, unsigned id, unsigned timestamp, unsigned type) {
    struct scope previous = active;
    active = lookup(device, id);
    pthread_mutex_lock(&context_lock);
    int pending = timestamp_pending(find_context(device, id), timestamp);
    pthread_mutex_unlock(&context_lock);
    if (pending) {
        active = previous;
        fprintf(stderr, "GSLDRM check-pending device=%u id=%u timestamp=%u type=%u status=0\n", device, id, timestamp, type);
        return 0; /* GSL boolean false: not submitted, therefore not complete. */
    }
    int rc = check_original(device, id, timestamp, type);
    int saved = errno;
    fprintf(stderr, "GSLDRM check device=%u id=%u timestamp=%u type=%u status=%d\n", device, id, timestamp, type, rc);
    active = previous;
    errno = saved;
    return rc;
}
static int wait_timestamp(unsigned device, unsigned id, unsigned timestamp, uintptr_t extra, unsigned timeout) {
    struct scope previous = active;
    active = lookup(device, id);
    if (timeout == UINT32_MAX) await_submission(device, id, timestamp);
    int rc = wait_original(device, id, timestamp, extra, timeout);
    int saved = errno;
    fprintf(stderr, "GSLDRM timestamp-wait device=%u id=%u timestamp=%u extra=%lx timeout=%u status=%d tid=%d submitting=%d\n",
        device, id, timestamp, (unsigned long)extra, timeout, rc, gettid(), submitting != NULL);
    if (rc < 0) {
        unsigned index = 0;
        _Unwind_Backtrace(trace_frame, &index);
    }
    active = previous;
    errno = saved;
    return rc;
}
static int read_timestamp(unsigned device, uintptr_t extra, unsigned id, unsigned type, unsigned *timestamp) {
    struct scope previous = active;
    active = lookup(device, id);
    int rc = read_original(device, extra, id, type, timestamp);
    int saved = errno;
    fprintf(stderr, "GSLDRM timestamp-read device=%u id=%u type=%u timestamp=%u status=%d\n",
        device, id, type, !rc && timestamp ? *timestamp : 0, rc);
    active = previous;
    errno = saved;
    return rc;
}
/* Publish the stock timestamp-to-fence association only after issue returns.
 * This wakes completion threads without substituting a successful GPU wait. */
static int issue_commands(unsigned device, unsigned id, void *ibs, unsigned count,
                          void *objects, unsigned object_count, unsigned *timestamp, unsigned flags) {
    struct submission issued = {0}, *previous = submitting;
    submitting = &issued;
    fprintf(stderr, "GSLDRM issue-begin device=%u id=%u flags=%x tid=%d\n", device, id, flags, gettid());
    int rc = issue_original(device, id, ibs, count, objects, object_count, timestamp, flags);
    int saved = errno;
    submitting = previous;
    pthread_mutex_lock(&context_lock);
    struct context *c = find_context(device, id);
    if (c) {
        if (!rc && timestamp) {
            if (!c->submitted || (int32_t)(*timestamp - c->timestamp) > 0)
                c->timestamp = *timestamp;
            c->submitted = 1;
        }
        else c->issue_failed = 1;
    }
    pthread_cond_broadcast(&context_changed);
    pthread_mutex_unlock(&context_lock);
    fprintf(stderr, "GSLDRM issue device=%u id=%u timestamp=%u flags=%x status=%d submits=%u fd=%d queue=%u fence=%u\n",
        device, id, !rc && timestamp ? *timestamp : 0, flags, rc,
        issued.count, issued.fd, issued.queue, issued.fence);
    errno = saved;
    return rc;
}
static int gsl_close(int fd) {
    int rc = close_original(fd), saved = errno;
    if (rc == 0 || saved != EBADF) forget(fd, 0, 1);
    errno = saved;
    return rc;
}
/* Bionic/GSL's ioctl calls use a third argument. This worker has no unrelated
 * application workloads; trace only DRM requests and preserve errno exactly. */
/* Lab: buffer sizes by DRM fd and GEM handle (for the dump marking). */
static struct { int fd; uint64_t *sizes; } handle_sizes[4];
static pthread_mutex_t handle_sizes_lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t *sizes_for(int fd) {
    for (int i = 0; i < 4; ++i) {
        if (handle_sizes[i].sizes && handle_sizes[i].fd == fd) return handle_sizes[i].sizes;
        if (!handle_sizes[i].sizes) {
            handle_sizes[i].sizes = calloc(65536, sizeof(uint64_t));
            handle_sizes[i].fd = fd;
            return handle_sizes[i].sizes;
        }
    }
    return NULL;
}
static void remember_size(int fd, uint32_t handle, uint64_t size) {
    pthread_mutex_lock(&handle_sizes_lock);
    uint64_t *sizes = handle < 65536 ? sizes_for(fd) : NULL;
    if (sizes) sizes[handle] = size;
    pthread_mutex_unlock(&handle_sizes_lock);
}
static uint64_t handle_size(int fd, uint32_t handle) {
    pthread_mutex_lock(&handle_sizes_lock);
    uint64_t *sizes = handle < 65536 ? sizes_for(fd) : NULL;
    const uint64_t size = sizes ? sizes[handle] : 0;
    pthread_mutex_unlock(&handle_sizes_lock);
    return size;
}
static int gsl_ioctl(int fd, int request, ...) {
    va_list ap; va_start(ap, request); void *arg = va_arg(ap, void *); va_end(ap);
    unsigned command = (unsigned)request;
    int drm = (command >> 8 & 255) == 'd';
    uint32_t adjusted_wait[8];
    if (fix_wait && drm && (command & 255) == 0x47 && (command >> 16 & 0x3fff) == sizeof(adjusted_wait) && arg) {
        memcpy(adjusted_wait, arg, sizeof(adjusted_wait));
        if (adjusted_wait[6] == 0) {
            if (active.valid && active.fd == fd) adjusted_wait[6] = active.queue;
            else fprintf(stderr, "GSLDRM unscoped wait fd=%d fence=%u\n", fd, adjusted_wait[0]);
            if (adjusted_wait[6]) {
                fprintf(stderr, "GSLDRM context wait queue 0 -> %u for fence=%u\n", adjusted_wait[6], adjusted_wait[0]);
                arg = adjusted_wait;
            }
        }
    }
    struct { uint64_t size; uint32_t flags, handle; } gem_new;
    if (coherent_request && drm && (command & 255) == 0x42 && (command >> 16 & 0x3fff) == sizeof(gem_new) && arg) {
        memcpy(&gem_new, arg, sizeof(gem_new));
        if ((gem_new.flags & 0x000f0000) == 0x00020000) {	/* MSM_BO_WC -> MSM_BO_CACHED_COHERENT */
            gem_new.flags = (gem_new.flags & ~0x000f0000u) | 0x00080000;
            int rc = ioctl_original(fd, request, &gem_new);
            int saved = errno;
            if (rc == 0) ((uint32_t *)arg)[3] = gem_new.handle;
            fprintf(stderr, "GSLDRM coherent allocation size=%llu status=%d\n", (unsigned long long)gem_new.size, rc);
            errno = saved;
            return rc;
        }
    }
    /* Lab: while hrhook/dump-bos exists, every buffer of 4 MiB or less that
     * a submission lists is marked MSM_SUBMIT_BO_DUMP, so msm's rd capture
     * (rd_full off) records this process's commands, state and textures but
     * not its large frames or the desktop's buffers. */
    if (drm && (command & 255) == 0x46 && (command >> 16 & 0x3fff) >= 40 && arg &&
        access("/data/local/omarchy-aps/hrhook/dump-bos", F_OK) == 0) {
        const uint32_t *words = arg;
        uint32_t *bos = (uint32_t *)(uintptr_t)*(const uint64_t *)(words + 4);
        for (uint32_t i = 0; bos && i < words[2]; ++i) {
            const uint64_t size = handle_size(fd, bos[i * 4 + 1]);
            if (size && size <= (4u << 20)) bos[i * 4] |= 0x0004;
        }
    }
    int rc = ioctl_original(fd, request, arg);
    int saved = errno;
    if (rc == 0 && drm && arg && (command & 255) == 0x42 && (command >> 16 & 0x3fff) == 16)
        remember_size(fd, ((const uint32_t *)arg)[3], *(const uint64_t *)arg);
    if (rc == 0 && drm && arg && (command & 255) == 0x2e && (command >> 16 & 0x3fff) == 12) {
        const off_t length = lseek(((const int32_t *)arg)[2], 0, SEEK_END);
        if (length > 0) remember_size(fd, ((const uint32_t *)arg)[0], (uint64_t)length);
    }
    if (rc == 0 && coherent_import_request && drm && (command & 255) == 0x2e && (command >> 16 & 0x3fff) == 12 && arg) {
        struct { int32_t fd; uint32_t handle; } mark = { fd, ((uint32_t *)arg)[0] };
        if (coherent_import_device < 0)
            coherent_import_device = open("/dev/msm-coherent-import", O_RDWR | O_CLOEXEC);
        int status = coherent_import_device < 0 ? -1 :
            ioctl_original(coherent_import_device, (int)_IOW('M', 0x01, __typeof__(mark)), &mark);
        coherent_import_status = status == 0 ? 1 : -errno;
        fprintf(stderr, "GSLDRM coherent import handle=%u status=%d\n", mark.handle, coherent_import_status);
        coherent_import_request = 0;
    }
    if (((unsigned)request >> 8 & 255) == 'd') {
        fprintf(stderr, "GSLDRM ioctl fd=%d request=%08x status=%d errno=%d\n", fd, request, rc, rc < 0 ? saved : 0);
        /* The arguments that place buffers in the GPU's address space:
         * GET_PARAM (pipe, param, value), GEM_NEW (size, flags, handle),
         * GEM_INFO (handle, info, value), PRIME imports (fd, size,
         * handle) and GEM_CLOSE. */
        const unsigned nr = command & 255, size = command >> 16 & 0x3fff;
        const uint32_t *w = arg;
        if (arg && nr == 0x40 && size == 24)
            fprintf(stderr, "GSLDRM param pipe=%u param=%u value=%#llx\n", w[0], w[1], *(const unsigned long long *)(w + 2));
        else if (arg && nr == 0x42 && size == 16)
            fprintf(stderr, "GSLDRM new size=%#llx flags=%#x handle=%u\n", *(const unsigned long long *)w, w[2], w[3]);
        else if (arg && nr == 0x43 && size == 24)
            fprintf(stderr, "GSLDRM info handle=%u info=%u value=%#llx\n", w[0], w[1], *(const unsigned long long *)(w + 2));
        else if (arg && nr == 0x2e && size == 12) {
            const off_t length = lseek(w[2], 0, SEEK_END);
            fprintf(stderr, "GSLDRM import dmabuf=%d size=%#llx handle=%u\n", (int)w[2], (unsigned long long)length, w[0]);
        } else if (arg && nr == 0x09 && size == 8)
            fprintf(stderr, "GSLDRM close handle=%u\n", w[0]);
        if (arg && ((unsigned)request & 255) == 0x46 && ((unsigned)request >> 16 & 0x3fff) >= 40) {
            const uint32_t *words = arg;
            if (rc == 0 && submitting) {
                submitting->count++; submitting->fd = fd;
                submitting->queue = words[9]; submitting->fence = words[1];
            }
            fprintf(stderr, "GSLDRM submit flags=%x fence=%u bos=%u commands=%u queue=%u\n",
                words[0], words[1], words[2], words[3], words[9]);
            if (rc == 0 && sync_submit) {
                /* Experimental synchronous import mode must not return CPU
                 * ownership until the actual kernel fence completes, even if
                 * the legacy userspace completion bookkeeping is wrong. The
                 * queue/fence come from this successful real submit. Preserve
                 * all stock timestamp checks and their errors for diagnosis. */
                struct { uint32_t fence, flags; int64_t sec, nsec; uint32_t queue, pad; } wait = {0};
                _Static_assert(sizeof(wait) == 32, "MSM wait fence ABI");
                struct timespec deadline;
                if (clock_gettime(CLOCK_MONOTONIC, &deadline)) _exit(86);
                wait.fence = words[1]; wait.queue = words[9];
                wait.sec = deadline.tv_sec + 30; wait.nsec = deadline.tv_nsec;
                int status;
                do { status = ioctl_original(fd, (int)_IOW('d', 0x47, __typeof__(wait)), &wait); }
                while (status < 0 && errno == EINTR);
                fprintf(stderr, "GSLDRM synchronous-submit fd=%d queue=%u fence=%u status=%d errno=%d\n",
                    fd, wait.queue, wait.fence, status, status < 0 ? errno : 0);
                if (status) { fprintf(stderr, "GSLDRM synchronous completion failed\n"); _exit(86); }
            }
        }
        if (rc == 0 && arg && (command & 255) == 0x4a && (command >> 16 & 0x3fff) == 12 && creating) {
            creating->valid = 1; creating->fd = fd; creating->queue = ((uint32_t *)arg)[2]; creating->creates++;
        }
        if (rc == 0 && arg && (command & 255) == 0x4b && (command >> 16 & 0x3fff) == 4)
            forget(fd, *(uint32_t *)arg, 0);
        if (arg && ((unsigned)request & 255) == 0x47 && ((unsigned)request >> 16 & 0x3fff) >= 28) {
            const uint32_t *words = arg;
            fprintf(stderr, "GSLDRM wait fence=%u flags=%x queue=%u\n", words[0], words[1], words[6]);
        }
    }
    errno = saved;
    return rc;
}
static int allocate_wc(unsigned device, uint64_t flags, uint64_t size, void *descriptor) {
    uint64_t requested = flags;
    const int writeback = (flags & UINT64_C(0x0c000000)) == UINT64_C(0x0c000000);
    if (writeback)
        flags &= ~UINT64_C(0x8c000000);
    coherent_request = coherent_alloc && writeback;
    int rc = allocate_original(device, flags, size, descriptor);
    coherent_request = 0;
    fprintf(stderr, "GSLDRM allocation flags=%llx effective=%llx size=%llu status=%d\n",
        (unsigned long long)requested, (unsigned long long)flags, (unsigned long long)size, rc);
    return rc;
}
/* Trace the real external-memory dispatch without changing its cache policy,
 * descriptor, or return value. Absence of this trace on a failed CL import
 * distinguishes an earlier rejection from a DRM PRIME import failure. */
static int import_external(int fd, uintptr_t host, uint64_t size, uint64_t offset,
                           unsigned type, void *descriptor, unsigned flags) {
    int rc = import_original(fd, host, size, offset, type, descriptor, flags);
    int saved = errno;
    fprintf(stderr, "GSLDRM external fd=%d host=%p size=%llu offset=%llu type=%u flags=%x status=%d\n",
        fd, (void *)host, (unsigned long long)size, (unsigned long long)offset,
        type, flags, rc);
    errno = saved;
    return rc;
}
static void write_slot(void **slot, void *replacement) {
    long pagesize = sysconf(_SC_PAGESIZE);
    if (pagesize <= 0) abort();
    uintptr_t page = (uintptr_t)slot & ~((uintptr_t)pagesize - 1);
    if (mprotect((void *)page, (size_t)pagesize, PROT_READ | PROT_WRITE)) abort();
    *slot = replacement;
    if (mprotect((void *)page, (size_t)pagesize, PROT_READ)) abort();
}
static void replace(void **table, void *original, void *replacement) {
    unsigned matches = 0;
    void **slot = NULL;
    for (unsigned i = 0; i < 592 / sizeof(void *); i++) {
        if (table[i] == original) { slot = &table[i]; matches++; }
    }
    if (!original || matches != 1) abort();
    write_slot(slot, replacement);
}
/* GSL's DRM backend answers only a few device properties (DEVICE_INFO and
 * two more) and returns -6 for the rest. Stock KGSL answers them from the
 * device tree and its gen8_0_1 table; without UBWC_MODE GSL takes "UBWC
 * NONE" and tiles CPU uploads for the 4-channel macrotile while the A830 is
 * set to 8-channel (RBBM_NC_MODE_CNTL 1, as KGSL and msm both program it):
 * half of every uploaded texture lands in the wrong place (October 19).
 * These are KGSL's answers on this phone (qcom,ubwc-mode 5; gen8_0_1:
 * highest bank bit 16, minimum access length 32, UCHE GMEM at
 * ALIGN(12 MiB, 64 MiB)). APS_GSL_KGSL_PROPS=0 leaves GSL's own. */
static int (*getproperty_original)(unsigned, unsigned, void *, unsigned);
static int kgsl_props = 1;
static int get_property(unsigned device, unsigned type, void *value, unsigned size) {
    int rc = getproperty_original(device, type, value, size);
    const char *answered = "";
    if (rc && kgsl_props && value) {
        if (size == 4 && (type == 0x1B || type == 0x17 || type == 0x1A)) {
            *(uint32_t *)value = type == 0x1B ? 5 : type == 0x17 ? 16 : 32;
            rc = 0; answered = " (KGSL's value)";
        } else if (type == 0x13 && size == 8) {
            *(uint64_t *)value = UINT64_C(0x4000000);
            rc = 0; answered = " (KGSL's value)";
        }
    }
    fprintf(stderr, "GSLDRM property type=%#x size=%u status=%d%s\n", type, size, rc, answered);
    return rc;
}
/* Where GSL actually takes them from: its device info (the KGSL backend
 * fills it from properties; ioctl_kgsl_device_getinfo_ext). The DRM
 * backend's own ioctl_drm_device_getinfo_ext knows three Adreno 6xx chips;
 * for the A830 it leaves the UBWC mode unset ("NONE"), the highest bank bit
 * unset and the minimum access length at 64. Fields (valid bits in +0x20):
 * +0x28 UCHE GMEM address (0x1), +0x44 highest bank bit (0x8), +0x48 UBWC
 * mode as GSL numbers it (KGSL UBWC 5.0 -> 7; 0x10), +0x4c minimum access
 * length (0x20); +0x4 the chip ID. */
static int (*getinfo_original)(unsigned, void *);
static int get_info(unsigned device, void *info) {
    const int rc = getinfo_original(device, info);
    uint8_t *i = info;
    if (rc || !kgsl_props || !i) return rc;
    const uint32_t chip = *(uint32_t *)(i + 4);
    if (chip == 0x44050001 && !(*(uint64_t *)(i + 0x20) & 0x10)) {
        *(uint64_t *)(i + 0x28) = UINT64_C(0x4000000);
        *(uint32_t *)(i + 0x44) = 16;
        *(uint32_t *)(i + 0x48) = 7;
        *(uint32_t *)(i + 0x4c) = 32;
        *(uint64_t *)(i + 0x20) |= 0x1 | 0x8 | 0x10 | 0x20;
        fprintf(stderr, "GSLDRM device info: A830 given KGSL's UBWC 5.0, bank bit 16, access length 32, UCHE GMEM 0x4000000\n");
    }
    return rc;
}
static void setup(void) {
    const char *mode = getenv("APS_DRM_FIX_WAIT");
    fix_wait = mode && !strcmp(mode, "1");
    mode = getenv("APS_CL_SYNC_IMPORT");
    sync_submit = mode && !strcmp(mode, "1");
    /* The import bridge already finishes each command that uses an imported
     * buffer; APS_DRM_ASYNC_SUBMIT=1 stops waiting on every other submit. */
    mode = getenv("APS_DRM_ASYNC_SUBMIT");
    if (mode && !strcmp(mode, "1")) sync_submit = 0;
    mode = getenv("APS_DRM_COHERENT");
    coherent_alloc = mode && !strcmp(mode, "1");
    if (sync_submit && !fix_wait) abort();
    void *gsl = dlopen("libgsl.so", RTLD_NOW | RTLD_LOCAL);
    if (!gsl) { fprintf(stderr, "GSLDRM load: %s\n", dlerror()); abort(); }
    void **table = dlsym(gsl, "gsl_drm_ioctl_ops");
    if (!table) abort();
    // Firmware hash is checked by the runner. Only GSL's own imported ioctl
    // and close slots are routed through us, preserving their exact previous
    // implementations. This also works inside APS's separate linker namespace.
    Dl_info info = {0};
    if (!dladdr(table, &info) || !info.dli_fbase) abort();
    void **ioctl_slot = (void **)((char *)info.dli_fbase + 0x229150);
    void **close_slot = (void **)((char *)info.dli_fbase + 0x2290d0);
    ioctl_original = (int (*)(int, int, ...))*ioctl_slot;
    close_original = (int (*)(int))*close_slot;
    if (!ioctl_original || !close_original) abort();
    write_slot(ioctl_slot, (void *)gsl_ioctl);
    write_slot(close_slot, (void *)gsl_close);
    allocate_original = dlsym(gsl, "ioctl_drm_sharedmem_alloc");
    replace(table, (void *)allocate_original, (void *)allocate_wc);
    import_original = dlsym(gsl, "ioctl_drm_sharedmem_map_ext_fd");
    replace(table, (void *)import_original, (void *)import_external);
    mode = getenv("APS_GSL_KGSL_PROPS");
    kgsl_props = !mode || strcmp(mode, "0");
    getproperty_original = dlsym(gsl, "ioctl_drm_device_getproperty");
    unsigned getproperty_slots = 0;
    for (unsigned i = 0; getproperty_original && i < 592 / sizeof(void *); i++)
        getproperty_slots += table[i] == (void *)getproperty_original;
    if (getproperty_slots == 1) replace(table, (void *)getproperty_original, (void *)get_property);
    else fprintf(stderr, "GSLDRM property hook skipped: %u table slots\n", getproperty_slots);
    getinfo_original = dlsym(gsl, "ioctl_drm_device_getinfo_ext");
    unsigned getinfo_slots = 0;
    for (unsigned i = 0; getinfo_original && i < 592 / sizeof(void *); i++)
        getinfo_slots += table[i] == (void *)getinfo_original;
    if (getinfo_slots == 1) replace(table, (void *)getinfo_original, (void *)get_info);
    else fprintf(stderr, "GSLDRM device info hook skipped: %u table slots\n", getinfo_slots);
    if (fix_wait) {
        create_original = dlsym(gsl, "ioctl_drm_context_create");
        destroy_original = dlsym(gsl, "ioctl_drm_context_destroy");
        check_original = dlsym(gsl, "ioctl_drm_cmdstream_checktimestamp");
        wait_original = dlsym(gsl, "ioctl_drm_cmdstream_waittimestampevent");
        read_original = dlsym(gsl, "ioctl_drm_cmdstream_readtimestamp");
        issue_original = dlsym(gsl, "ioctl_drm_cmdstream_issueibcmds");
        replace(table, (void *)create_original, (void *)create_context);
        replace(table, (void *)destroy_original, (void *)destroy_context);
        replace(table, (void *)check_original, (void *)check_timestamp);
        replace(table, (void *)wait_original, (void *)wait_timestamp);
        replace(table, (void *)read_original, (void *)read_timestamp);
        replace(table, (void *)issue_original, (void *)issue_commands);
    }
    char hooks[96];
    snprintf(hooks, sizeof(hooks), "%p,%p,%p", (void *)coherent_hook_magic, (void *)aps_gsl_coherent_import,
             (void *)aps_gsl_coherent_import_result);
    setenv("APS_GSL_COHERENT_HOOKS", hooks, 1);
    fprintf(stderr, "GSLDRM WC allocator and context-aware waits=%d synchronous-submit=%d coherent=%d enabled\n",
        fix_wait, sync_submit, coherent_alloc);
}
void aps_gsl_drm_initialize(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, setup);
}
__attribute__((constructor)) static void initialize(void) {
    const char *defer = getenv("APS_DRM_DEFER_INIT");
    if (!defer || strcmp(defer, "1")) aps_gsl_drm_initialize();
}
