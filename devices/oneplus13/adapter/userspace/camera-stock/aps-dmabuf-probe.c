/* SPDX-License-Identifier: MIT
 * Numerical test of stock OpenCL importing an actual mainline dma-buf.
 * External allocation alignment/padding follow cl_qcom_ion_host_ptr.
 */
#define CL_TARGET_OPENCL_VERSION 120
#include <CL/cl.h>
#include <CL/cl_ext.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/dma-heap.h>
#include <linux/dma-buf.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define LOAD(name) __typeof__(&name) p_##name = dlsym(lib, #name); if (!p_##name) return 1
#define CALL(expr) do { status = (expr); if (status) goto done; } while (0)

int main(int argc, char **argv)
{
    cl_uint cache = CL_MEM_HOST_WRITEBACK_QCOM;
    int explicit_sync = 1;
    int direct_host = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--iocoherent")) cache = CL_MEM_HOST_IOCOHERENT_QCOM;
        else if (!strcmp(argv[i], "--cl-sync-only")) explicit_sync = 0;
        else if (!strcmp(argv[i], "--direct-host")) direct_host = 1;
        else return 2;
    }
    if (direct_host) {
        const char *bridge = getenv("APS_CL_SYNC_IMPORT");
        if (!bridge || strcmp(bridge, "1") || cache != CL_MEM_HOST_IOCOHERENT_QCOM) return 2;
        explicit_sync = 0;
    }
    setbuf(stdout, NULL);
    void *lib = dlopen("libOpenCL.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fprintf(stderr, "%s\n", dlerror()); return 1; }
    LOAD(clGetPlatformIDs); LOAD(clGetDeviceIDs); LOAD(clGetDeviceInfo);
    LOAD(clCreateContext); LOAD(clCreateCommandQueue); LOAD(clCreateBuffer);
    LOAD(clCreateProgramWithSource); LOAD(clBuildProgram); LOAD(clCreateKernel);
    LOAD(clSetKernelArg); LOAD(clEnqueueNDRangeKernel); LOAD(clFinish);
    LOAD(clEnqueueMapBuffer); LOAD(clEnqueueUnmapMemObject);
    LOAD(clReleaseMemObject); LOAD(clReleaseKernel); LOAD(clReleaseProgram);
    LOAD(clReleaseCommandQueue); LOAD(clReleaseContext);
    cl_platform_id platform;
    cl_device_id device;
    cl_context context = NULL;
    cl_command_queue queue = NULL;
    cl_mem buffer = NULL;
    cl_program program = NULL;
    cl_kernel kernel = NULL;
    cl_int status = 0;
    int result = 1, heap = -1, fd = -1;
    void *host = MAP_FAILED, *mapped = NULL;
    char *extensions = NULL;
    size_t allocation = 0, page = 0, padding = 0;
    /* APS_DMA_BYTES: buffer size (default 24 MiB); small buffers stay in the
     * CPU caches, which shows an incoherent GPU path immediately.
     * APS_DMA_FINISH=1: clFinish before the direct CPU read (coherent imports
     * pass through the bridge without its own completion wait). */
    const char *size_env = getenv("APS_DMA_BYTES");
    const size_t requested = size_env ? strtoul(size_env, NULL, 0) : 25165824;
    if (requested < 4096 || requested > 268435456) return 2;
    const size_t count = requested / sizeof(cl_uint), bytes = count * sizeof(cl_uint);
    const char *finish_env = getenv("APS_DMA_FINISH");
    const int finish_before_read = finish_env && !strcmp(finish_env, "1");
    const char *stage = "discovery";
    CALL(p_clGetPlatformIDs(1, &platform, NULL));
    CALL(p_clGetDeviceIDs(platform, CL_DEVICE_TYPE_GPU, 1, &device, NULL));
    size_t extension_bytes = 0;
    CALL(p_clGetDeviceInfo(device, CL_DEVICE_EXTENSIONS, 0, NULL, &extension_bytes));
    if (!extension_bytes || extension_bytes > 65536) goto done;
    extensions = calloc(extension_bytes + 1, 1);
    if (!extensions) goto done;
    CALL(p_clGetDeviceInfo(device, CL_DEVICE_EXTENSIONS, extension_bytes, extensions, NULL));
    printf("DMA import: device extensions=%s\n", extensions);
    CALL(p_clGetDeviceInfo(device, CL_DEVICE_PAGE_SIZE_QCOM, sizeof(page), &page, NULL));
    CALL(p_clGetDeviceInfo(device, CL_DEVICE_EXT_MEM_PADDING_IN_BYTES_QCOM, sizeof(padding), &padding, NULL));
    if (!page || (page & (page - 1)) || page > 65536 || padding > 1048576) goto done;
    allocation = (bytes + padding + page - 1) & ~(page - 1);
    printf("DMA import: page=%zu padding=%zu allocation=%zu cache=%x explicit-sync=%d direct-host=%d\n",
           page, padding, allocation, cache, explicit_sync, direct_host);
    stage = "heap";
    heap = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
    if (heap < 0) { perror(stage); goto done; }
    struct dma_heap_allocation_data alloc = {.len = allocation, .fd_flags = O_RDWR | O_CLOEXEC};
    if (ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &alloc)) { perror("allocate"); goto done; }
    fd = alloc.fd;
    host = mmap(NULL, allocation, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (host == MAP_FAILED || (uintptr_t)host % page) goto done;
    stage = "context";
    context = p_clCreateContext(NULL, 1, &device, NULL, NULL, &status);
    if (!context || status) goto done;
    queue = p_clCreateCommandQueue(context, device, 0, &status);
    if (!queue || status) goto done;
    stage = "import";
    cl_mem_ion_host_ptr ion = {{CL_MEM_ION_HOST_PTR_QCOM, cache}, fd, host};
    buffer = p_clCreateBuffer(context, CL_MEM_USE_HOST_PTR | CL_MEM_EXT_HOST_PTR_QCOM, bytes, &ion, &status);
    if (!buffer || status) goto done;
    stage = "build-kernel";
    const char *source = "__kernel void imported(__global uint *a) { size_t i = get_global_id(0); a[i] = a[i] * 3u + 1u; }";
    program = p_clCreateProgramWithSource(context, 1, &source, NULL, &status);
    if (!program || status) goto done;
    CALL(p_clBuildProgram(program, 1, &device, NULL, NULL, NULL));
    kernel = p_clCreateKernel(program, "imported", &status);
    if (!kernel || status) goto done;
    CALL(p_clSetKernelArg(kernel, 0, sizeof(buffer), &buffer));
    size_t total_mismatches = 0;
    for (unsigned round = 0; round < 4; round++) {
        stage = "cpu-write";
        mapped = direct_host ? host : p_clEnqueueMapBuffer(queue, buffer, CL_TRUE, CL_MAP_WRITE, 0, bytes, 0, NULL, NULL, &status);
        if (!mapped || status) goto done;
        struct dma_buf_sync sync = {.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE};
        if (explicit_sync && ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync)) { perror("sync start write"); goto done; }
        cl_uint salt = 9u + round * 0x9e3779b9u;
        for (size_t i = 0; i < count; i++) ((cl_uint *)mapped)[i] = (cl_uint)i * 17u + salt;
        sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE;
        if (explicit_sync && ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync)) { perror("sync end write"); goto done; }
        if (!direct_host) CALL(p_clEnqueueUnmapMemObject(queue, buffer, mapped, 0, NULL, NULL));
        mapped = NULL;
        stage = "kernel";
        CALL(p_clEnqueueNDRangeKernel(queue, kernel, 1, NULL, &count, NULL, 0, NULL, NULL));
        if (finish_before_read) CALL(p_clFinish(queue));
        stage = "cpu-read";
        mapped = direct_host ? host : p_clEnqueueMapBuffer(queue, buffer, CL_TRUE, CL_MAP_READ, 0, bytes, 0, NULL, NULL, &status);
        if (!mapped || status) goto done;
        sync.flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ;
        if (explicit_sync && ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync)) { perror("sync start read"); goto done; }
        size_t mismatches = 0, runs = 0, first = 0;
        int in_run = 0;
        for (size_t i = 0; i <= count; i++) {
            const int bad = i < count && ((cl_uint *)mapped)[i] != ((cl_uint)i * 17u + salt) * 3u + 1u;
            mismatches += bad;
            if (bad && !in_run) { first = i; in_run = 1; }
            if (!bad && in_run) {
                in_run = 0;
                if (runs++ < 8)	/* where they are, as byte ranges */
                    printf("DMA import mismatch bytes %#zx-%#zx (%zu)%s\n", first * 4, i * 4, (i - first) * 4,
                           ((cl_uint *)mapped)[first] == 0 ? " zero" : "");
            }
        }
        printf("DMA import arithmetic: round=%u samples=%zu mismatches=%zu runs=%zu mapped-original=%d first=%u\n",
               round, count, mismatches, runs, mapped == host, ((cl_uint *)mapped)[0]);
        total_mismatches += mismatches;
        sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ;
        if (explicit_sync && ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync)) { perror("sync end read"); goto done; }
        if (!direct_host) CALL(p_clEnqueueUnmapMemObject(queue, buffer, mapped, 0, NULL, NULL));
        mapped = NULL;
        CALL(p_clFinish(queue));
    }
    stage = "verify";
    result = total_mismatches != 0;
done:
    if (mapped && queue && buffer && !direct_host) p_clEnqueueUnmapMemObject(queue, buffer, mapped, 0, NULL, NULL);
    if (queue && p_clFinish(queue)) result = 1;
    if (kernel && p_clReleaseKernel(kernel)) result = 1;
    if (program && p_clReleaseProgram(program)) result = 1;
    if (buffer && p_clReleaseMemObject(buffer)) result = 1;
    if (queue && p_clReleaseCommandQueue(queue)) result = 1;
    if (context && p_clReleaseContext(context)) result = 1;
    if (host != MAP_FAILED && munmap(host, allocation)) result = 1;
    if (fd >= 0 && close(fd)) result = 1;
    if (heap >= 0 && close(heap)) result = 1;
    free(extensions);
    printf("DMA import execution: stage=%s status=%d result=%s\n", stage, status, result ? "fail" : "pass");
    return result;
}
