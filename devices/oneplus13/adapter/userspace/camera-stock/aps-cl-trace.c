/* SPDX-License-Identifier: MIT
 * Diagnostic OpenCL interposer. Every call forwards unchanged to the stock
 * library unless APS_CL_SYNC_IMPORT explicitly enables the synchronous
 * external-buffer experiment. DT_NEEDED exposes APIs not wrapped here.
 * Private mount only.
 * Kernel sources/binaries are proprietary: dumps belong in ignored out/.
 */
#define _GNU_SOURCE
#define CL_TARGET_OPENCL_VERSION 300
#define CL_USE_DEPRECATED_OPENCL_1_2_APIS
#include <CL/cl.h>
#include <CL/cl_ext.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static pthread_once_t once = PTHREAD_ONCE_INIT;
static void *original;
static atomic_uint events, blobs;
static atomic_size_t dump_bytes;
static void init(void) {
    original = dlopen("libCLorig.so", RTLD_NOW | RTLD_LOCAL);
    if (!original) { fprintf(stderr, "CLTRACE fatal: %s\n", dlerror()); abort(); }
}
static void *resolve(const char *name) {
    pthread_once(&once, init);
    void *p = dlsym(original, name);
    if (!p) { fprintf(stderr, "CLTRACE missing original %s\n", name); abort(); }
    return p;
}
#define ORIGINAL(name) __typeof__(&name) real = (__typeof__(&name))resolve(#name)
static void trace(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void trace(const char *fmt, ...) {
    unsigned id = atomic_fetch_add(&events, 1);
    if (id > 20000) return;
    flockfile(stderr);
    fprintf(stderr, "CLTRACE %u ", id);
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    fputc('\n', stderr); funlockfile(stderr);
}
static void dump(const void *data, size_t size, const char *kind, unsigned part, void *caller) {
    unsigned id = atomic_fetch_add(&blobs, 1);
    Dl_info info = {0}; dladdr(caller, &info);
    trace("blob=%u part=%u kind=%s size=%zu caller=%s", id, part, kind, size,
          info.dli_fname ? info.dli_fname : "unknown");
    const char *dir = getenv("APS_CL_DUMP_DIR");
    if (!dir || !data || size > 16 * 1024 * 1024) return;
    if (atomic_fetch_add(&dump_bytes, size) > 128 * 1024 * 1024) return;
    char path[512];
    int n = snprintf(path, sizeof(path), "%s/%06u.%s", dir, id, kind);
    if (n < 0 || (size_t)n >= sizeof(path)) return;
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) { trace("dump=%u open errno=%d", id, errno); return; }
    size_t done = 0;
    while (done < size) {
        ssize_t written = write(fd, (const char *)data + done, size - done);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) break;
        done += (size_t)written;
    }
    close(fd);
    trace("dump=%u written=%zu/%zu", id, done, size);
}
cl_program clCreateProgramWithSource(cl_context c, cl_uint count, const char **strings,
                                    const size_t *lengths, cl_int *error) {
    ORIGINAL(clCreateProgramWithSource);
    cl_program p = real(c, count, strings, lengths, error);
    trace("source program=%p count=%u status=%d", (void *)p, count, error ? *error : 9999);
    if (strings) for (cl_uint i = 0; i < count; i++) if (strings[i]) {
        size_t n = lengths && lengths[i] ? lengths[i] : strlen(strings[i]);
        dump(strings[i], n, "cl", i, __builtin_return_address(0));
    }
    return p;
}
cl_program clCreateProgramWithBinary(cl_context c, cl_uint count, const cl_device_id *devices,
        const size_t *lengths, const unsigned char **binaries, cl_int *binary_status, cl_int *error) {
    /* Explicit fault injection, never enabled by tracing alone. This checks
     * whether stock algorithms can recover from a nonportable GPU binary by
     * supplying source. It does not pretend that any GPU work succeeded. */
    const char *reject = getenv("APS_CL_REJECT_BINARY");
    if (reject && !strcmp(reject, "1")) {
        if (error) *error = CL_INVALID_BINARY;
        if (binary_status) for (cl_uint i = 0; i < count; i++) binary_status[i] = CL_INVALID_BINARY;
        trace("INJECT binary rejected count=%u status=%d", count, CL_INVALID_BINARY);
        return NULL;
    }
    ORIGINAL(clCreateProgramWithBinary);
    cl_program p = real(c, count, devices, lengths, binaries, binary_status, error);
    trace("binary program=%p count=%u status=%d", (void *)p, count, error ? *error : 9999);
    if (lengths && binaries) for (cl_uint i = 0; i < count; i++) {
        trace("binary part=%u status=%d", i, binary_status ? binary_status[i] : 9999);
        dump(binaries[i], lengths[i], "bin", i, __builtin_return_address(0));
    }
    return p;
}
cl_int clBuildProgram(cl_program p, cl_uint count, const cl_device_id *devices, const char *options,
                      void (CL_CALLBACK *notify)(cl_program, void *), void *data) {
    ORIGINAL(clBuildProgram);
    cl_int rc = real(p, count, devices, options, notify, data);
    trace("build program=%p options=%s status=%d", (void *)p, options ? options : "(null)", rc);
    return rc;
}
cl_int clCompileProgram(cl_program p, cl_uint count, const cl_device_id *devices, const char *options,
        cl_uint nheaders, const cl_program *headers, const char **names,
        void (CL_CALLBACK *notify)(cl_program, void *), void *data) {
    ORIGINAL(clCompileProgram);
    cl_int rc = real(p, count, devices, options, nheaders, headers, names, notify, data);
    trace("compile program=%p options=%s status=%d", (void *)p, options ? options : "(null)", rc);
    return rc;
}
cl_kernel clCreateKernel(cl_program p, const char *name, cl_int *error) {
    ORIGINAL(clCreateKernel);
    cl_kernel k = real(p, name, error);
    trace("kernel=%p program=%p name=%s status=%d", (void *)k, (void *)p,
          name ? name : "(null)", error ? *error : 9999);
    return k;
}
static void host_info(cl_mem_flags flags, const void *host) {
    if ((flags & CL_MEM_EXT_HOST_PTR_QCOM) && host) {
        const cl_mem_ext_host_ptr *h = host;
        trace("host allocation=0x%x cache=0x%x", h->allocation_type, h->host_cache_policy);
        if (h->allocation_type == CL_MEM_ION_HOST_PTR_QCOM) {
            const cl_mem_ion_host_ptr *ion = host;
            trace("host ion fd=%d ptr=%p", ion->ion_filedesc, ion->ion_hostptr);
        }
    }
}
static void trace_caller(const char *operation, void *caller) {
    Dl_info info = {0};
    dladdr(caller, &info);
    trace("caller operation=%s module=%s offset=%llx", operation,
          info.dli_fname ? info.dli_fname : "unknown",
          (unsigned long long)((uintptr_t)caller - (uintptr_t)info.dli_fbase));
}
#include "aps-cl-import-bridge.h"
cl_mem clCreateBuffer(cl_context c, cl_mem_flags flags, size_t size, void *host, cl_int *error) {
    cl_mem m = import_create(c, flags, size, host, error);
    trace("buffer=%p flags=%llx size=%zu status=%d", (void *)m,
          (unsigned long long)flags, size, error ? *error : 9999);
    host_info(flags, host);
    trace_caller("create-buffer", __builtin_return_address(0));
    return m;
}
cl_mem clCreateSubBuffer(cl_mem parent, cl_mem_flags flags, cl_buffer_create_type type,
                         const void *info, cl_int *error) {
    ORIGINAL(clCreateSubBuffer);
    cl_mem memory = real(parent, flags, type, info, error);
    import_alias(memory, parent);
    return memory;
}
cl_int clRetainKernel(cl_kernel kernel) {
    ORIGINAL(clRetainKernel);
    int bridge = import_bridge_enabled();
    if (bridge) pthread_mutex_lock(&import_dispatch);
    cl_int rc = real(kernel);
    if (bridge) {
        if (!rc) import_kernel_record(kernel)->references++;
        pthread_mutex_unlock(&import_dispatch);
    }
    return rc;
}
cl_int clReleaseKernel(cl_kernel kernel) {
    ORIGINAL(clReleaseKernel);
    int bridge = import_bridge_enabled();
    if (bridge) pthread_mutex_lock(&import_dispatch);
    cl_int rc = real(kernel);
    if (bridge) {
        if (!rc) import_release_kernel(kernel);
        pthread_mutex_unlock(&import_dispatch);
    }
    return rc;
}
cl_kernel clCloneKernel(cl_kernel kernel, cl_int *error) {
    if (import_bridge_enabled()) import_abort("kernel cloning requires argument tracking");
    ORIGINAL(clCloneKernel);
    return real(kernel, error);
}
cl_mem clCreateImage(cl_context c, cl_mem_flags flags, const cl_image_format *format,
                    const cl_image_desc *desc, void *host, cl_int *error) {
    ORIGINAL(clCreateImage);
    cl_mem m = real(c, flags, format, desc, host, error);
    trace("image=%p flags=%llx format=%x/%x type=%x width=%zu height=%zu depth=%zu row=%zu buffer=%p status=%d",
        (void *)m, (unsigned long long)flags, format ? format->image_channel_order : 0,
        format ? format->image_channel_data_type : 0, desc ? desc->image_type : 0,
        desc ? desc->image_width : 0, desc ? desc->image_height : 0, desc ? desc->image_depth : 0,
        desc ? desc->image_row_pitch : 0, desc ? (void *)desc->buffer : NULL, error ? *error : 9999);
    if (m && desc) import_alias(m, desc->buffer);
    host_info(flags, host); return m;
}
cl_int clGetDeviceInfo(cl_device_id device, cl_device_info param, size_t size, void *value, size_t *actual) {
    ORIGINAL(clGetDeviceInfo);
    cl_int rc = real(device, param, size, value, actual);
    trace("device-info param=%x size=%zu status=%d", param, size, rc);
    if (rc == CL_SUCCESS && value && (param == CL_DEVICE_EXTENSIONS || param == CL_DEVICE_NAME ||
        param == CL_DEVICE_VERSION || param == CL_DEVICE_OPENCL_C_VERSION))
        trace("device-string param=%x value=%.*s", param, (int)(size > 8192 ? 8192 : size), (char *)value);
    return rc;
}
void *clGetExtensionFunctionAddress(const char *name) {
    if (import_bridge_enabled()) import_abort("extension dispatch requires an audited adapter");
    ORIGINAL(clGetExtensionFunctionAddress);
    void *p = real(name); trace("extension name=%s address=%p", name ? name : "(null)", p); return p;
}
void *clGetExtensionFunctionAddressForPlatform(cl_platform_id platform, const char *name) {
    if (import_bridge_enabled()) import_abort("extension dispatch requires an audited adapter");
    ORIGINAL(clGetExtensionFunctionAddressForPlatform);
    void *p = real(platform, name); trace("platform-extension name=%s address=%p", name ? name : "(null)", p); return p;
}
cl_int clSetKernelArg(cl_kernel kernel, cl_uint index, size_t size, const void *value) {
    ORIGINAL(clSetKernelArg);
    int bridge = import_bridge_enabled();
    if (bridge) pthread_mutex_lock(&import_dispatch);
    cl_int rc = real(kernel, index, size, value);
    if (bridge) {
        if (!rc) import_set_argument(kernel, index, size, value);
        pthread_mutex_unlock(&import_dispatch);
    }
    trace("arg kernel=%p index=%u size=%zu local=%d status=%d", (void *)kernel, index, size, !value, rc);
    if (value && size == sizeof(uint64_t)) {
        uint64_t bits;
        memcpy(&bits, value, sizeof(bits));
        trace("arg-bits kernel=%p index=%u bits=%llx", (void *)kernel, index, (unsigned long long)bits);
    }
    return rc;
}
cl_int clEnqueueNDRangeKernel(cl_command_queue q, cl_kernel k, cl_uint dim, const size_t *offset,
        const size_t *global, const size_t *local, cl_uint count, const cl_event *wait, cl_event *event) {
    ORIGINAL(clEnqueueNDRangeKernel);
    struct import_scope imported = import_before(q, k, 0, NULL, count, wait, NULL, 0);
    trace("enqueue-begin queue=%p kernel=%p wait-count=%u", (void *)q, (void *)k, count);
    cl_int rc = real(q, k, dim, offset, global, local, count, wait, event);
    import_after(q, &imported);
    trace("enqueue kernel=%p dims=%u global=%zu,%zu,%zu local=%zu,%zu,%zu status=%d", (void *)k, dim,
        global && dim > 0 ? global[0] : 0, global && dim > 1 ? global[1] : 0, global && dim > 2 ? global[2] : 0,
        local && dim > 0 ? local[0] : 0, local && dim > 1 ? local[1] : 0, local && dim > 2 ? local[2] : 0, rc);
    return rc;
}
void *clEnqueueMapBuffer(cl_command_queue q, cl_mem b, cl_bool blocking, cl_map_flags flags,
        size_t offset, size_t size, cl_uint count, const cl_event *wait, cl_event *event, cl_int *error) {
    ORIGINAL(clEnqueueMapBuffer);
    struct import_scope imported = import_before(q, NULL, 1, &b, count, wait, NULL, 0);
    void *p = real(q, b, blocking, flags, offset, size, count, wait, event, error);
    import_after(q, &imported);
    trace("map-buffer queue=%p buffer=%p blocking=%u flags=%llx offset=%zu size=%zu ptr=%p status=%d",
          (void *)q, (void *)b, blocking, (unsigned long long)flags, offset, size, p, error ? *error : 9999);
    trace_caller("map-buffer", __builtin_return_address(0));
    return p;
}
void *clEnqueueMapImage(cl_command_queue q, cl_mem b, cl_bool blocking, cl_map_flags flags,
        const size_t *origin, const size_t *region, size_t *row, size_t *slice,
        cl_uint count, const cl_event *wait, cl_event *event, cl_int *error) {
    ORIGINAL(clEnqueueMapImage);
    struct import_scope imported = import_before(q, NULL, 1, &b, count, wait, NULL, 0);
    void *p = real(q, b, blocking, flags, origin, region, row, slice, count, wait, event, error);
    import_after(q, &imported);
    trace("map-image queue=%p image=%p blocking=%u flags=%llx ptr=%p status=%d",
          (void *)q, (void *)b, blocking, (unsigned long long)flags, p, error ? *error : 9999);
    trace_caller("map-image", __builtin_return_address(0));
    return p;
}
cl_int clEnqueueUnmapMemObject(cl_command_queue q, cl_mem b, void *ptr,
        cl_uint count, const cl_event *wait, cl_event *event) {
    ORIGINAL(clEnqueueUnmapMemObject);
    struct import_scope imported = import_before(q, NULL, 1, &b, count, wait, NULL, 0);
    cl_int rc = real(q, b, ptr, count, wait, event);
    import_after(q, &imported);
    trace("unmap queue=%p buffer=%p ptr=%p status=%d", (void *)q, (void *)b, ptr, rc);
    return rc;
}
cl_int clFinish(cl_command_queue q) {
    ORIGINAL(clFinish);
    cl_int rc = real(q);
    if (import_bridge_enabled()) {
        pthread_mutex_lock(&import_dispatch);
        pthread_mutex_unlock(&import_dispatch);
    }
    trace("finish queue=%p status=%d", (void *)q, rc);
    trace_caller("finish", __builtin_return_address(0));
    return rc;
}
cl_int clWaitForEvents(cl_uint count, const cl_event *events) {
    ORIGINAL(clWaitForEvents);
    cl_int rc = real(count, events);
    if (import_bridge_enabled()) {
        pthread_mutex_lock(&import_dispatch);
        pthread_mutex_unlock(&import_dispatch);
    }
    trace("wait-events count=%u status=%d", count, rc);
    return rc;
}
cl_int clReleaseMemObject(cl_mem b) {
    ORIGINAL(clReleaseMemObject);
    cl_int rc = real(b);
    trace("release buffer=%p status=%d", (void *)b, rc);
    return rc;
}
/* Memory commands also transfer ownership. They cannot bypass the synchronous
 * import adapter merely because no NDRange is enqueued by that operation. */
#define MEMORY_COMMAND(name, signature, arguments, first, second, host, bytes) \
cl_int name signature { \
    ORIGINAL(name); \
    cl_mem operands[] = {first, second}; \
    struct import_scope imported = import_before(q, NULL, 2, operands, n, wait, host, bytes); \
    cl_int rc = real arguments; \
    import_after(q, &imported); \
    trace(#name " queue=%p status=%d", (void *)q, rc); \
    return rc; \
}
MEMORY_COMMAND(clEnqueueWriteBuffer,
    (cl_command_queue q, cl_mem b, cl_bool block, size_t off, size_t size, const void *ptr,
     cl_uint n, const cl_event *wait, cl_event *event), (q, b, block, off, size, ptr, n, wait, event), b, NULL, ptr, size)
MEMORY_COMMAND(clEnqueueCopyBuffer,
    (cl_command_queue q, cl_mem src, cl_mem dst, size_t so, size_t dest, size_t size,
     cl_uint n, const cl_event *wait, cl_event *event), (q, src, dst, so, dest, size, n, wait, event), src, dst, NULL, 0)
MEMORY_COMMAND(clEnqueueFillBuffer,
    (cl_command_queue q, cl_mem b, const void *pattern, size_t ps, size_t off, size_t size,
     cl_uint n, const cl_event *wait, cl_event *event), (q, b, pattern, ps, off, size, n, wait, event), b, NULL, pattern, ps)
MEMORY_COMMAND(clEnqueueReadImage,
    (cl_command_queue q, cl_mem b, cl_bool block, const size_t *origin, const size_t *region,
     size_t row, size_t slice, void *ptr, cl_uint n, const cl_event *wait, cl_event *event),
    (q, b, block, origin, region, row, slice, ptr, n, wait, event), b, NULL, ptr, SIZE_MAX)
MEMORY_COMMAND(clEnqueueWriteImage,
    (cl_command_queue q, cl_mem b, cl_bool block, const size_t *origin, const size_t *region,
     size_t row, size_t slice, const void *ptr, cl_uint n, const cl_event *wait, cl_event *event),
    (q, b, block, origin, region, row, slice, ptr, n, wait, event), b, NULL, ptr, SIZE_MAX)
MEMORY_COMMAND(clEnqueueCopyImage,
    (cl_command_queue q, cl_mem src, cl_mem dst, const size_t *so, const size_t *dest,
     const size_t *region, cl_uint n, const cl_event *wait, cl_event *event),
    (q, src, dst, so, dest, region, n, wait, event), src, dst, NULL, 0)
MEMORY_COMMAND(clEnqueueCopyImageToBuffer,
    (cl_command_queue q, cl_mem src, cl_mem dst, const size_t *so, const size_t *region,
     size_t off, cl_uint n, const cl_event *wait, cl_event *event),
    (q, src, dst, so, region, off, n, wait, event), src, dst, NULL, 0)
MEMORY_COMMAND(clEnqueueCopyBufferToImage,
    (cl_command_queue q, cl_mem src, cl_mem dst, size_t off, const size_t *dest, const size_t *region,
     cl_uint n, const cl_event *wait, cl_event *event), (q, src, dst, off, dest, region, n, wait, event), src, dst, NULL, 0)
MEMORY_COMMAND(clEnqueueFillImage,
    (cl_command_queue q, cl_mem b, const void *color, const size_t *origin, const size_t *region,
     cl_uint n, const cl_event *wait, cl_event *event), (q, b, color, origin, region, n, wait, event), b, NULL, color, 16)
MEMORY_COMMAND(clEnqueueReadBufferRect,
    (cl_command_queue q, cl_mem b, cl_bool block, const size_t *bo, const size_t *ho,
     const size_t *region, size_t br, size_t bs, size_t hr, size_t hs, void *ptr,
     cl_uint n, const cl_event *wait, cl_event *event),
    (q, b, block, bo, ho, region, br, bs, hr, hs, ptr, n, wait, event), b, NULL, ptr, SIZE_MAX)
MEMORY_COMMAND(clEnqueueWriteBufferRect,
    (cl_command_queue q, cl_mem b, cl_bool block, const size_t *bo, const size_t *ho,
     const size_t *region, size_t br, size_t bs, size_t hr, size_t hs, const void *ptr,
     cl_uint n, const cl_event *wait, cl_event *event),
    (q, b, block, bo, ho, region, br, bs, hr, hs, ptr, n, wait, event), b, NULL, ptr, SIZE_MAX)
MEMORY_COMMAND(clEnqueueCopyBufferRect,
    (cl_command_queue q, cl_mem src, cl_mem dst, const size_t *so, const size_t *dest,
     const size_t *region, size_t sr, size_t ss, size_t dr, size_t ds,
     cl_uint n, const cl_event *wait, cl_event *event),
    (q, src, dst, so, dest, region, sr, ss, dr, ds, n, wait, event), src, dst, NULL, 0)
#undef MEMORY_COMMAND
cl_int clSetEventCallback(cl_event event, cl_int type,
                         void (CL_CALLBACK *callback)(cl_event, cl_int, void *), void *data) {
    if (import_bridge_enabled()) import_abort("asynchronous host callbacks are not supported");
    ORIGINAL(clSetEventCallback);
    return real(event, type, callback, data);
}
cl_int clEnqueueReadBuffer(cl_command_queue q, cl_mem b, cl_bool blocking, size_t offset,
        size_t size, void *ptr, cl_uint count, const cl_event *wait, cl_event *event) {
    ORIGINAL(clEnqueueReadBuffer);
    struct import_scope imported = import_before(q, NULL, 1, &b, count, wait, ptr, size);
    cl_int rc = real(q, b, blocking, offset, size, ptr, count, wait, event);
    import_after(q, &imported);
    trace("read buffer=%p blocking=%u offset=%zu size=%zu status=%d", (void *)b, blocking, offset, size, rc);
    return rc;
}
