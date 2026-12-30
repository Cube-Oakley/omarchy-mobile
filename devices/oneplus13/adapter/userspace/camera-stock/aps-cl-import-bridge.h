/* SPDX-License-Identifier: MIT
 * Synchronous diagnostic for stock HDR's direct host accesses. Included by
 * aps-cl-trace.c after resolve()/trace(); not a production OpenCL ICD.
 * Only command operands transition to GPU ownership. Different CPU workers
 * may populate different allocations in one context. DMA-buf aliases share
 * ownership, and real retained CL references protect each submitted operand.
 */
#include <linux/dma-buf.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>

struct import_allocation {
    int fd, cpu_owned, coherent;
    size_t bytes;
    dev_t device;
    ino_t inode;
    unsigned references;
    struct import_allocation *next;
};
struct imported_buffer {
    cl_context context;
    cl_mem memory;
    uintptr_t host;
    size_t size;
    uint64_t generation;
    struct import_allocation *allocation;
    struct imported_buffer *next;
};
struct import_argument {
    cl_uint index;
    cl_mem memory;
    uint64_t generation;
    struct import_argument *next;
};
struct import_kernel {
    cl_kernel kernel;
    unsigned references;
    struct import_argument *arguments;
    struct import_kernel *next;
};
/* Metadata/destructor lock is separate from command serialization: driver
 * destruction callbacks can run while a real blocking API is in progress. */
static pthread_mutex_t import_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t import_dispatch = PTHREAD_MUTEX_INITIALIZER;
static struct imported_buffer *imported_buffers;
static struct import_allocation *import_allocations;
static struct import_kernel *import_kernels;
static uint64_t import_generation;
#define IMPORT_MAX_OPERANDS 256
struct import_scope {
    int locked, serial;
    size_t count, allocations;
    cl_mem memory[IMPORT_MAX_OPERANDS];
    struct import_allocation *allocation[IMPORT_MAX_OPERANDS];
};
/* Cumulative cost of the adapter's ownership transitions, printed every 64
 * commands (stderr, not the capped trace). */
static atomic_ullong stat_commands, stat_syncs, stat_sync_bytes, stat_sync_ns,
    stat_finish_ns, stat_wait_ns, stat_lock_ns;
static uint64_t import_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}
static void import_abort(const char *reason);
#define CL_MEM_DMABUF_HOST_PTR_QCOM_OMARCHY 0x411D	/* not in Khronos cl_ext.h */
/* APS_CL_COHERENT_IMPORT=1: aps-gsl-drm-probe maps each new import that
 * stock asked IO-coherent with the GPU snooping CPU caches (kernel side:
 * msm-coherent-import), as stock's KGSL does. While every live import is
 * coherent, commands pass straight through: no ownership transitions, cache
 * maintenance, completion waits or serialization. One non-coherent import
 * (the kernel refused) brings back the synchronous path for everything. */
static int coherent_mode = -1;
static void (*coherent_mark)(int);
static int (*coherent_result)(void);
static atomic_int noncoherent_live;
/* APS_CL_COHERENT_SYNC (diagnostic): end|start|both keeps that half of the
 * ownership-transition cache maintenance for coherent imports too. */
static int coherent_sync = -1;
static int import_coherent_sync(void) {
    if (coherent_sync < 0) {
        const char *v = getenv("APS_CL_COHERENT_SYNC");
        coherent_sync = !v ? 0 : !strcmp(v, "end") ? 1 : !strcmp(v, "start") ? 2 : !strcmp(v, "both") ? 3 : 0;
    }
    return coherent_sync;
}
static int import_coherent_enabled(void) {
    if (coherent_mode < 0) {
        const char *v = getenv("APS_CL_COHERENT_IMPORT");
        int enabled = v && !strcmp(v, "1");
        if (enabled) {
            /* Published by aps-gsl-drm-probe (another linker namespace). */
            const char *hooks = getenv("APS_GSL_COHERENT_HOOKS");
            void *magic = NULL, *mark = NULL, *result = NULL;
            if (!hooks || sscanf(hooks, "%p,%p,%p", &magic, &mark, &result) != 3 || !magic || !mark || !result ||
                ((long (*)(void))magic)() != 0x4d4349) import_abort("coherent import hooks");
            coherent_mark = (void (*)(int))mark;
            coherent_result = (int (*)(void))result;
        }
        coherent_mode = enabled;
    }
    return coherent_mode;
}
static int import_bridge_enabled(void) {
    const char *v = getenv("APS_CL_SYNC_IMPORT");
    return v && !strcmp(v, "1");
}
static void import_abort(const char *reason) {
    trace("IMPORT fatal: %s errno=%d", reason, errno);
    _exit(86);
}
static void import_sync(int fd, uint64_t flags, size_t bytes) {
    struct dma_buf_sync sync = {.flags = flags | DMA_BUF_SYNC_RW};
    int rc;
    const uint64_t start = import_now();
    do { rc = ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync); } while (rc && errno == EINTR);
    if (rc) import_abort("DMA_BUF_IOCTL_SYNC");
    atomic_fetch_add(&stat_sync_ns, import_now() - start);
    atomic_fetch_add(&stat_syncs, 1);
    atomic_fetch_add(&stat_sync_bytes, bytes);
}
static struct imported_buffer *import_lookup(cl_mem memory) {
    for (struct imported_buffer *p = imported_buffers; p; p = p->next)
        if (p->memory == memory) return p;
    return NULL;
}
/* Requires import_lock, including the reservation held during construction. */
static void import_drop_allocation(struct import_allocation *a) {
    if (!a->references) import_abort("allocation reference underflow");
    if (--a->references) return;
    if (!a->cpu_owned) import_abort("destroyed GPU-owned allocation");
    struct import_allocation **link = &import_allocations;
    while (*link && *link != a) link = &(*link)->next;
    if (!*link) import_abort("missing allocation");
    *link = a->next;
    if (!a->coherent) { import_sync(a->fd, DMA_BUF_SYNC_END, a->bytes); atomic_fetch_sub(&noncoherent_live, 1); }
    close(a->fd);
    free(a);
}
static void CL_CALLBACK import_destroy(cl_mem memory, void *data) {
    struct imported_buffer *item = data;
    pthread_mutex_lock(&import_lock);
    struct imported_buffer **link = &imported_buffers;
    while (*link && *link != item) link = &(*link)->next;
    if (!*link || item->memory != memory) import_abort("unexpected buffer destruction");
    *link = item->next;
    import_drop_allocation(item->allocation);
    pthread_mutex_unlock(&import_lock);
    trace("IMPORT destroyed buffer=%p", (void *)memory);
    free(item);
}
static void import_register(struct imported_buffer *item, cl_mem memory) {
    item->memory = memory;
    pthread_mutex_lock(&import_lock);
    if (import_lookup(memory)) import_abort("duplicate live CL object");
    item->generation = ++import_generation;
    item->next = imported_buffers;
    imported_buffers = item;
    pthread_mutex_unlock(&import_lock);
    __typeof__(&clSetMemObjectDestructorCallback) callback = resolve("clSetMemObjectDestructorCallback");
    if (callback(memory, import_destroy, item)) import_abort("destructor registration");
    trace("IMPORT registered buffer=%p context=%p bytes=%zu fd=%d generation=%llu",
          (void *)memory, (void *)item->context, item->size, item->allocation->fd,
          (unsigned long long)item->generation);
}
static cl_mem import_create(cl_context context, cl_mem_flags flags, size_t size,
                            void *host, cl_int *error) {
    __typeof__(&clCreateBuffer) create = resolve("clCreateBuffer");
    if (!import_bridge_enabled() || !(flags & CL_MEM_EXT_HOST_PTR_QCOM) || !host)
        return create(context, flags, size, host, error);
    cl_mem_ext_host_ptr *ext = host;
    if (ext->host_cache_policy != CL_MEM_HOST_IOCOHERENT_QCOM)
        return create(context, flags, size, host, error);
    /* Stock's dma-buf descriptor (0x411D; feature 73's full-resolution
     * planes) has the ION layout: libCB reads the fd at offset 8 for both.
     * An explicit access flag may accompany the host pointer. */
    const cl_mem_flags access = CL_MEM_READ_WRITE | CL_MEM_READ_ONLY | CL_MEM_WRITE_ONLY;
    if ((ext->allocation_type != CL_MEM_ION_HOST_PTR_QCOM &&
         ext->allocation_type != CL_MEM_DMABUF_HOST_PTR_QCOM_OMARCHY) ||
        (flags & ~access) != (CL_MEM_USE_HOST_PTR | CL_MEM_EXT_HOST_PTR_QCOM) ||
        __builtin_popcountll(flags & access) > 1) {
        trace("IMPORT unsupported: flags=%#llx type=%#x policy=%#x size=%zu",
              (unsigned long long)flags, (unsigned)ext->allocation_type,
              (unsigned)ext->host_cache_policy, size);
        import_abort("unsupported coherent descriptor or flags");
    }
    cl_mem_ion_host_ptr adapted = *(cl_mem_ion_host_ptr *)host;
    if (!adapted.ion_hostptr || !size || size > UINTPTR_MAX - (uintptr_t)adapted.ion_hostptr)
        import_abort("invalid external allocation range");
    struct stat st;
    if (fstat(adapted.ion_filedesc, &st)) import_abort("dma-buf stat");
    struct imported_buffer *item = calloc(1, sizeof(*item));
    if (!item) import_abort("allocation");
    item->context = context; item->host = (uintptr_t)adapted.ion_hostptr; item->size = size;
    pthread_mutex_lock(&import_dispatch);
    pthread_mutex_lock(&import_lock);
    struct import_allocation *a;
    for (a = import_allocations; a; a = a->next)
        if (a->device == st.st_dev && a->inode == st.st_ino) break;
    if (!a) {
        a = calloc(1, sizeof(*a));
        if (!a) import_abort("allocation record");
        a->fd = fcntl(adapted.ion_filedesc, F_DUPFD_CLOEXEC, 0);
        if (a->fd < 0) import_abort("duplicate dma-buf");
        a->device = st.st_dev; a->inode = st.st_ino;
        const off_t end = lseek(a->fd, 0, SEEK_END);
        a->bytes = end > 0 ? (size_t)end : 0;
        a->coherent = -1;	/* decided by the first import below */
        a->cpu_owned = 1;
        a->next = import_allocations; import_allocations = a;
    }
    if (!a->cpu_owned) import_abort("import while GPU owns allocation");
    a->references++;
    item->allocation = a;
    pthread_mutex_unlock(&import_lock);
    adapted.ext_host_ptr.host_cache_policy = CL_MEM_HOST_WRITEBACK_QCOM;
    adapted.ion_filedesc = a->fd;
    cl_int status = CL_SUCCESS;
    const int first = a->coherent < 0;
    if (first && import_coherent_enabled()) coherent_mark(1);
    cl_mem memory = create(context, flags, size, &adapted, &status);
    if (first) {
        if (import_coherent_enabled()) {
            coherent_mark(0);
            a->coherent = memory && !status && coherent_result() == 1;
        } else a->coherent = 0;
        trace("IMPORT allocation fd=%d bytes=%zu coherent=%d", a->fd, a->bytes, a->coherent);
        if (!a->coherent) {
            /* Preserve producer writes before acquiring the initial CPU phase. */
            import_sync(a->fd, DMA_BUF_SYNC_END, a->bytes);
            import_sync(a->fd, DMA_BUF_SYNC_START, a->bytes);
            atomic_fetch_add(&noncoherent_live, 1);
        }
    }
    if (error) *error = status;
    if (!memory || status) {
        pthread_mutex_lock(&import_lock);
        import_drop_allocation(a);
        pthread_mutex_unlock(&import_lock);
        free(item);
    } else import_register(item, memory);
    pthread_mutex_unlock(&import_dispatch);
    return memory;
}
static void import_alias(cl_mem memory, cl_mem parent) {
    if (!memory || !parent || !import_bridge_enabled()) return;
    pthread_mutex_lock(&import_dispatch);
    pthread_mutex_lock(&import_lock);
    struct imported_buffer *source = import_lookup(parent), *item = NULL;
    if (source) {
        item = calloc(1, sizeof(*item));
        if (!item) import_abort("alias allocation");
        /* Whole-allocation sync intentionally covers even a subrange alias. */
        item->context = source->context; item->allocation = source->allocation;
        item->host = source->host; item->size = source->size;
        item->allocation->references++;
    }
    pthread_mutex_unlock(&import_lock);
    if (item) import_register(item, memory);
    pthread_mutex_unlock(&import_dispatch);
}
/* Kernel records are protected by import_dispatch. No lasting memory retain:
 * a stale argument is rejected using its generation, even if a handle is reused. */
static struct import_kernel *import_kernel_record(cl_kernel kernel) {
    for (struct import_kernel *p = import_kernels; p; p = p->next)
        if (p->kernel == kernel) return p;
    struct import_kernel *p = calloc(1, sizeof(*p));
    if (!p) import_abort("kernel record");
    p->kernel = kernel; p->references = 1;
    p->next = import_kernels; import_kernels = p;
    return p;
}
static void import_set_argument(cl_kernel kernel, cl_uint index, size_t size, const void *value) {
    struct import_kernel *k = import_kernel_record(kernel);
    struct import_argument *arg;
    for (arg = k->arguments; arg; arg = arg->next) if (arg->index == index) break;
    if (!arg) {
        arg = calloc(1, sizeof(*arg));
        if (!arg) import_abort("kernel argument");
        arg->index = index; arg->next = k->arguments; k->arguments = arg;
    }
    arg->memory = NULL; arg->generation = 0;
    if (value && size == sizeof(cl_mem)) {
        cl_mem memory;
        memcpy(&memory, value, sizeof(memory));
        pthread_mutex_lock(&import_lock);
        struct imported_buffer *p = import_lookup(memory);
        if (p) { arg->memory = memory; arg->generation = p->generation; }
        pthread_mutex_unlock(&import_lock);
    }
}
static void import_release_kernel(cl_kernel kernel) {
    struct import_kernel **link = &import_kernels;
    while (*link && (*link)->kernel != kernel) link = &(*link)->next;
    if (!*link) return;
    struct import_kernel *p = *link;
    if (--p->references) return;
    *link = p->next;
    while (p->arguments) {
        struct import_argument *arg = p->arguments;
        p->arguments = arg->next; free(arg);
    }
    free(p);
}
static void import_add_operand(struct import_scope *scope, cl_context context,
                               cl_mem memory, uint64_t generation) {
    struct imported_buffer *p = import_lookup(memory);
    if (!p) { if (generation) import_abort("released kernel argument"); return; }
    if (p->context != context || (generation && p->generation != generation))
        import_abort("invalid context or stale kernel argument");
    for (size_t i = 0; i < scope->count; i++) if (scope->memory[i] == memory) return;
    if (scope->count == IMPORT_MAX_OPERANDS) import_abort("operand limit");
    __typeof__(&clRetainMemObject) retain = resolve("clRetainMemObject");
    if (retain(memory)) import_abort("retain command operand");
    scope->memory[scope->count++] = memory;
    for (size_t i = 0; i < scope->allocations; i++)
        if (scope->allocation[i] == p->allocation) return;
    scope->allocation[scope->allocations++] = p->allocation;
}
static struct import_scope import_before(cl_command_queue queue, cl_kernel kernel,
        size_t count, const cl_mem *memory, cl_uint wait_count, const cl_event *wait,
        const void *host, size_t host_size) {
    struct import_scope scope = {0};
    if (!import_bridge_enabled()) return scope;
    if (import_coherent_enabled() && !atomic_load(&noncoherent_live) && !import_coherent_sync()) {
        /* APS_CL_COHERENT_SERIAL (diagnostic): 1 keeps one command at a
         * time, 2 also finishes each one; 0/unset passes straight through. */
        const char *v = getenv("APS_CL_COHERENT_SERIAL");
        scope.serial = v ? atoi(v) : 0;
        if (!scope.serial) return scope;
        if (wait_count) {
            __typeof__(&clWaitForEvents) wait_events = resolve("clWaitForEvents");
            if (wait_events(wait_count, wait)) import_abort("command dependencies");
        }
        pthread_mutex_lock(&import_dispatch);
        return scope;
    }
    /* Dependencies must resolve outside serialization, so another submitting
     * thread can satisfy them. The actual command still receives its wait list. */
    uint64_t start = import_now();
    if (wait_count) {
        __typeof__(&clWaitForEvents) wait_events = resolve("clWaitForEvents");
        if (wait_events(wait_count, wait)) import_abort("command dependencies");
    }
    atomic_fetch_add(&stat_wait_ns, import_now() - start);
    start = import_now();
    pthread_mutex_lock(&import_dispatch);
    atomic_fetch_add(&stat_lock_ns, import_now() - start);
    scope.locked = 1;
    cl_context context = NULL;
    __typeof__(&clGetCommandQueueInfo) info = resolve("clGetCommandQueueInfo");
    if (info(queue, CL_QUEUE_CONTEXT, sizeof(context), &context, NULL)) import_abort("queue context query");
    pthread_mutex_lock(&import_lock);
    if (kernel) {
        struct import_kernel *k = import_kernel_record(kernel);
        for (struct import_argument *arg = k->arguments; arg; arg = arg->next)
            if (arg->memory) import_add_operand(&scope, context, arg->memory, arg->generation);
    }
    for (size_t i = 0; i < count; i++) import_add_operand(&scope, context, memory[i], 0);
    if (host && host_size) {
        uintptr_t first = (uintptr_t)host;
        if (host_size > UINTPTR_MAX - first) import_abort("host transfer overflow");
        for (struct imported_buffer *p = imported_buffers; p; p = p->next) {
            if (first >= p->host + p->size || p->host >= first + host_size) continue;
            for (size_t i = 0; i < scope.allocations; i++)
                if (scope.allocation[i] == p->allocation)
                    import_abort("host transfer overlaps GPU operand");
        }
    }
    for (size_t i = 0; i < scope.allocations; i++) {
        struct import_allocation *a = scope.allocation[i];
        if (a->coherent && !import_coherent_sync()) continue;
        if (!a->cpu_owned) import_abort("allocation already GPU owned");
        if (!a->coherent || (import_coherent_sync() & 1)) import_sync(a->fd, DMA_BUF_SYNC_END, a->bytes);
        a->cpu_owned = 0;
    }
    pthread_mutex_unlock(&import_lock);
    return scope;
}
static void import_after(cl_command_queue queue, struct import_scope *scope) {
    if (scope->serial) {
        __typeof__(&clFinish) finish = resolve("clFinish");
        if (scope->serial > 1 && finish(queue)) import_abort("GPU completion failed");
        pthread_mutex_unlock(&import_dispatch);
        return;
    }
    if (!scope->locked) return;
    trace("IMPORT finish-begin queue=%p", (void *)queue);
    __typeof__(&clFinish) finish = resolve("clFinish");
    const uint64_t start = import_now();
    if (finish(queue)) import_abort("GPU completion failed");
    atomic_fetch_add(&stat_finish_ns, import_now() - start);
    pthread_mutex_lock(&import_lock);
    for (size_t i = 0; i < scope->allocations; i++) {
        struct import_allocation *a = scope->allocation[i];
        if (a->coherent && !import_coherent_sync()) continue;
        if (a->cpu_owned) import_abort("unexpected CPU ownership");
        if (!a->coherent || (import_coherent_sync() & 2)) import_sync(a->fd, DMA_BUF_SYNC_START, a->bytes);
        a->cpu_owned = 1;
    }
    pthread_mutex_unlock(&import_lock);
    __typeof__(&clReleaseMemObject) release = resolve("clReleaseMemObject");
    for (size_t i = 0; i < scope->count; i++)
        if (release(scope->memory[i])) import_abort("release command operand");
    trace("IMPORT completed queue=%p operands=%zu allocations=%zu", (void *)queue,
          scope->count, scope->allocations);
    const unsigned long long commands = atomic_fetch_add(&stat_commands, 1) + 1;
    if (commands % 64 == 0)
        fprintf(stderr, "IMPORT_STATS commands=%llu syncs=%llu sync_mib=%llu sync_ms=%.1f finish_ms=%.1f wait_ms=%.1f lock_ms=%.1f\n",
                commands, (unsigned long long)stat_syncs, (unsigned long long)(stat_sync_bytes >> 20),
                stat_sync_ns / 1e6, stat_finish_ns / 1e6, stat_wait_ns / 1e6, stat_lock_ns / 1e6);
    pthread_mutex_unlock(&import_dispatch);
}
