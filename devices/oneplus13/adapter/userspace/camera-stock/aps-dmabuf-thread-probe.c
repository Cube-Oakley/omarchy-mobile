/* SPDX-License-Identifier: MIT
 * Shared-context real GPU probe: two CPU workers, independent allocations,
 * duplicate dma-buf imports, subbuffers, buffer-backed images, parent release,
 * and alternating kernels. No caller map/unmap/cache synchronization.
 */
#define CL_TARGET_OPENCL_VERSION 120
#include <CL/cl.h>
#include <CL/cl_ext.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/dma-heap.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#define API(X) X(clGetPlatformIDs) X(clGetDeviceIDs) X(clGetDeviceInfo) \
 X(clCreateContext) X(clCreateCommandQueue) X(clCreateBuffer) X(clCreateSubBuffer) X(clCreateImage) \
 X(clCreateProgramWithSource) X(clBuildProgram) X(clGetProgramBuildInfo) X(clCreateKernel) \
 X(clSetKernelArg) X(clEnqueueNDRangeKernel) X(clFinish) X(clReleaseMemObject) \
 X(clReleaseKernel) X(clReleaseProgram) X(clReleaseCommandQueue) X(clReleaseContext)
#define DECL(name) static __typeof__(&name) p_##name;
API(DECL)
#undef DECL
static void fail(const char *op, int status) {
    fprintf(stderr, "DMA threaded FAIL: %s status=%d\n", op, status);
    _exit(1);
}
#define CHECK(expr) do { cl_int rc_ = (expr); if (rc_) fail(#expr, rc_); } while (0)
#define OBJECT(obj, expr) do { obj = (expr); if (!obj || status) fail(#expr, status); } while (0)
static cl_context context;
static cl_device_id device;
static cl_program program;
static pthread_barrier_t barrier;
static size_t allocation, bytes, count;
static const unsigned rounds = 8;
static void *worker(void *arg) {
    unsigned id = (unsigned)(uintptr_t)arg;
    cl_int status = 0;
    cl_command_queue queue;
    OBJECT(queue, p_clCreateCommandQueue(context, device, 0, &status));
    int heap = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
    if (heap < 0) fail("heap", -1);
    int fd[2];
    cl_uint *host[2];
    cl_mem buffer[2], duplicate, sub, images[2];
    for (unsigned j = 0; j < 2; j++) {
        struct dma_heap_allocation_data alloc = {.len=allocation, .fd_flags=O_RDWR|O_CLOEXEC};
        if (ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &alloc)) fail("allocate", -1);
        fd[j] = alloc.fd;
        host[j] = mmap(NULL, allocation, PROT_READ|PROT_WRITE, MAP_SHARED, fd[j], 0);
        if (host[j] == MAP_FAILED) fail("mmap", -1);
        cl_mem_ion_host_ptr ion = {{CL_MEM_ION_HOST_PTR_QCOM, CL_MEM_HOST_IOCOHERENT_QCOM}, fd[j], host[j]};
        OBJECT(buffer[j], p_clCreateBuffer(context, CL_MEM_USE_HOST_PTR|CL_MEM_EXT_HOST_PTR_QCOM, bytes, &ion, &status));
    }
    cl_mem_ion_host_ptr ion = {{CL_MEM_ION_HOST_PTR_QCOM, CL_MEM_HOST_IOCOHERENT_QCOM}, fd[0], host[0]};
    OBJECT(duplicate, p_clCreateBuffer(context, CL_MEM_USE_HOST_PTR|CL_MEM_EXT_HOST_PTR_QCOM, bytes, &ion, &status));
    cl_buffer_region region = {0, bytes};
    OBJECT(sub, p_clCreateSubBuffer(duplicate, CL_MEM_READ_WRITE, CL_BUFFER_CREATE_TYPE_REGION, &region, &status));
    cl_image_format format = {CL_R, CL_UNSIGNED_INT32};
    for (unsigned j = 0; j < 2; j++) {
        cl_image_desc desc = {.image_type=CL_MEM_OBJECT_IMAGE1D_BUFFER, .image_width=count, .buffer=buffer[j]};
        OBJECT(images[j], p_clCreateImage(context, CL_MEM_READ_WRITE, &format, &desc, NULL, &status));
    }
    CHECK(p_clReleaseMemObject(duplicate));
    CHECK(p_clReleaseMemObject(buffer[0]));
    cl_kernel kernels[2];
    OBJECT(kernels[0], p_clCreateKernel(program, "buffers", &status));
    OBJECT(kernels[1], p_clCreateKernel(program, "images", &status));
    CHECK(p_clSetKernelArg(kernels[0], 0, sizeof(sub), &sub));
    CHECK(p_clSetKernelArg(kernels[0], 1, sizeof(buffer[1]), &buffer[1]));
    CHECK(p_clSetKernelArg(kernels[1], 0, sizeof(images[0]), &images[0]));
    CHECK(p_clSetKernelArg(kernels[1], 1, sizeof(images[1]), &images[1]));
    for (unsigned r = 0; r < rounds; r++) {
        cl_uint salt = 0x9e3779b9u * (r + 1) + id;
        for (size_t i = 0; i < count; i++) {
            host[0][i] = (cl_uint)i * 17u + salt;
            host[1][i] = 0xdeadbeefu;
        }
        pthread_barrier_wait(&barrier);
        cl_kernel kernel = kernels[r % 2];
        CHECK(p_clSetKernelArg(kernel, 2, sizeof(salt), &salt));
        CHECK(p_clEnqueueNDRangeKernel(queue, kernel, 1, NULL, &count, NULL, 0, NULL, NULL));
        /* Read immediately: the adapter must complete/cache-sync before return. */
        size_t mismatch = 0;
        for (size_t i = 0; i < count; i++)
            if (host[1][i] != ((cl_uint)i * 17u + salt) * 3u + salt) mismatch++;
        printf("DMA threaded: worker=%u round=%u image=%u samples=%zu mismatches=%zu\n", id, r, r%2, count, mismatch);
        if (mismatch) fail("pixel values", -1);
        pthread_barrier_wait(&barrier);
    }
    CHECK(p_clFinish(queue));
    for (unsigned j = 0; j < 2; j++) {
        CHECK(p_clReleaseKernel(kernels[j]));
        CHECK(p_clReleaseMemObject(images[j]));
    }
    CHECK(p_clReleaseMemObject(sub));
    CHECK(p_clReleaseMemObject(buffer[1]));
    CHECK(p_clReleaseCommandQueue(queue));
    for (unsigned j = 0; j < 2; j++) {
        if (munmap(host[j], allocation) || close(fd[j])) fail("allocation cleanup", -1);
    }
    if (close(heap)) fail("heap close", -1);
    return NULL;
}
int main(void) {
    setbuf(stdout, NULL);
    const char *bridge = getenv("APS_CL_SYNC_IMPORT");
    if (!bridge || strcmp(bridge, "1")) return 2;
    void *lib = dlopen("libOpenCL.so", RTLD_NOW|RTLD_LOCAL);
    if (!lib) fail(dlerror(), -1);
#define LOAD(name) p_##name = dlsym(lib, #name); if (!p_##name) fail(#name, -1);
    API(LOAD)
#undef LOAD
    cl_platform_id platform;
    CHECK(p_clGetPlatformIDs(1, &platform, NULL));
    CHECK(p_clGetDeviceIDs(platform, CL_DEVICE_TYPE_GPU, 1, &device, NULL));
    size_t page=0, padding=0, max_image=0;
    CHECK(p_clGetDeviceInfo(device, CL_DEVICE_PAGE_SIZE_QCOM, sizeof(page), &page, NULL));
    CHECK(p_clGetDeviceInfo(device, CL_DEVICE_EXT_MEM_PADDING_IN_BYTES_QCOM, sizeof(padding), &padding, NULL));
    CHECK(p_clGetDeviceInfo(device, CL_DEVICE_IMAGE_MAX_BUFFER_SIZE, sizeof(max_image), &max_image, NULL));
    if (!page || (page & (page-1)) || page>65536 || padding>1048576 || max_image<65536) fail("limits", -1);
    count = 65536;
    bytes = count*sizeof(cl_uint);
    allocation=(bytes+padding+page-1)&~(page-1);
    cl_int status=0;
    OBJECT(context, p_clCreateContext(NULL, 1, &device, NULL, NULL, &status));
    const char *source =
        "__kernel void buffers(__global uint *src, __global uint *dst, uint salt) { size_t i=get_global_id(0); dst[i]=src[i]*3u+salt; }\n"
        "__kernel void images(read_only image1d_buffer_t src, write_only image1d_buffer_t dst, uint salt) { int i=get_global_id(0); write_imageui(dst,i,(uint4)(read_imageui(src,i).x*3u+salt,0,0,0)); }\n";
    OBJECT(program, p_clCreateProgramWithSource(context, 1, &source, NULL, &status));
    status=p_clBuildProgram(program, 1, &device, NULL, NULL, NULL);
    if (status) {
        char log[8192]={0};
        p_clGetProgramBuildInfo(program,device,CL_PROGRAM_BUILD_LOG,sizeof(log)-1,log,NULL);
        fprintf(stderr,"%s\n",log); fail("build",status);
    }
    if (pthread_barrier_init(&barrier,NULL,2)) fail("barrier",-1);
    pthread_t threads[2];
    for (uintptr_t i=0;i<2;i++) if (pthread_create(&threads[i],NULL,worker,(void*)i)) fail("thread",-1);
    for (unsigned i=0;i<2;i++) if (pthread_join(threads[i],NULL)) fail("join",-1);
    if (pthread_barrier_destroy(&barrier)) fail("barrier destroy",-1);
    CHECK(p_clReleaseProgram(program));
    CHECK(p_clReleaseContext(context));
    printf("DMA threaded PASS: workers=2 rounds=%u samples=%zu aliases=subbuffer,image,duplicate-import\n",rounds,2*rounds*count);
    return 0;
}
