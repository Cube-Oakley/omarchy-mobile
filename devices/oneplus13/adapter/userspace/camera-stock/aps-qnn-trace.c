/* SPDX-License-Identifier: MIT
 * Diagnostic QNN backend wrapper (lab only, bind-mounted privately over
 * libQnnHtp.so): forwards the backend's interface unchanged except that
 * memory registrations are remembered and graph executions logged. The
 * inputs and outputs of the first APS_QNN_DUMP (default 4) executions whose
 * first output has the shape APS_QNN_DUMP_SHAPE (say 1x496x656x3) are written
 * to APS_QNN_DUMP_DIR after the execution. The backend itself is the stock
 * library's same-length SONAME clone, libQnnHtq.so. Dumps hold image data
 * from the lab's own shots: they belong in ignored out/. Build (the clone:
 * the stock library with its SONAME changed to libQnnHtq.so, same length):
 *   $NDK/bin/clang --target=aarch64-linux-android34 --sysroot=$NDK/sysroot \
 *       -std=gnu11 -O2 -fPIC -shared -I $QAIRT/include/QNN aps-qnn-trace.c \
 *       -o libQnnHtp.so -ldl -Wl,-soname,libQnnHtp.so \
 *       -Wl,-rpath,/data/local/omarchy-aps/qnnwrap -L . -l:libQnnHtq.so
 * Both go to /data/local/omarchy-aps/qnnwrap; APS_QNN_TRACE=1 mounts it.
 */
#define _GNU_SOURCE
#include <QnnInterface.h>
#include <HTP/QnnHtpMem.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#define V QNN_INTERFACE_VER_NAME

static QnnInterface_t wrapped[4];
static const QnnInterface_t *wrappedList[4];
static QnnGraph_ExecuteFn_t realExecute;
static QnnMem_RegisterFn_t realRegister;

struct registration { Qnn_MemHandle_t handle; int fd; uint64_t offset; int type; };
static struct registration registrations[8192];
static int registered;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static atomic_int executions, dumped;

static size_t elementBytes(Qnn_DataType_t type)
{
    switch (type & 0xff) {
    case 0x08: return 1;
    case 0x16: return 2;
    case 0x32: return 4;
    case 0x64: return 8;
    default: return 0;
    }
}

static size_t tensorBytes(const Qnn_TensorV1_t *t)
{
    size_t bytes = elementBytes(t->dataType);
    for (uint32_t i = 0; i < t->rank; ++i) bytes *= t->dimensions[i];
    return bytes;
}

static void shape(const Qnn_TensorV1_t *t, char *out, size_t size)
{
    size_t used = 0;
    out[0] = 0;
    for (uint32_t i = 0; i < t->rank && used < size; ++i)
        used += (size_t)snprintf(out + used, size - used, i ? "x%u" : "%u", t->dimensions[i]);
}

static const struct registration *lookup(Qnn_MemHandle_t handle)
{
    for (int i = registered - 1; i >= 0; --i)
        if (registrations[i].handle == handle) return &registrations[i];
    return NULL;
}

static Qnn_ErrorHandle_t memRegister(Qnn_ContextHandle_t context, const Qnn_MemDescriptor_t *descriptors,
                                     uint32_t count, Qnn_MemHandle_t *handles)
{
    Qnn_ErrorHandle_t result = realRegister(context, descriptors, count, handles);
    if (result != QNN_SUCCESS) return result;
    pthread_mutex_lock(&lock);
    for (uint32_t i = 0; i < count && registered < (int)(sizeof(registrations) / sizeof(registrations[0])); ++i) {
        struct registration r = { handles[i], -1, 0, descriptors[i].memType };
        if (descriptors[i].memType == QNN_MEM_TYPE_ION) r.fd = descriptors[i].ionInfo.fd;
        else if (descriptors[i].memType == QNN_MEM_TYPE_DMA_BUF) r.fd = descriptors[i].dmaBufInfo.fd;
        else if (descriptors[i].memType == QNN_MEM_TYPE_CUSTOM && descriptors[i].customInfo) {
            const QnnMemHtp_Descriptor_t *htp = descriptors[i].customInfo;
            if (htp->type == QNN_HTP_MEM_SHARED_BUFFER) {
                r.fd = htp->sharedBufferConfig.fd;
                r.offset = htp->sharedBufferConfig.offset;
            }
        }
        registrations[registered++] = r;
    }
    pthread_mutex_unlock(&lock);
    return result;
}

static void dumpTensor(int execution, const char *direction, uint32_t index, const Qnn_TensorV1_t *t)
{
    const char *dir = getenv("APS_QNN_DUMP_DIR");
    if (!dir) return;
    const size_t bytes = tensorBytes(t);
    const void *data = NULL;
    void *map = MAP_FAILED;
    size_t mapLength = 0;
    int fd = -1;
    if (t->memType == QNN_TENSORMEMTYPE_RAW) {
        data = t->clientBuf.data;
        if (t->clientBuf.dataSize < bytes) return;
    } else if (t->memType == QNN_TENSORMEMTYPE_MEMHANDLE) {
        pthread_mutex_lock(&lock);
        const struct registration *r = lookup(t->memHandle);
        const int regFd = r ? r->fd : -1;
        const uint64_t offset = r ? r->offset : 0;
        pthread_mutex_unlock(&lock);
        if (regFd < 0) return;
        const uint64_t page = (uint64_t)sysconf(_SC_PAGESIZE), start = offset / page * page;
        mapLength = bytes + (offset - start);
        map = mmap(NULL, mapLength, PROT_READ, MAP_SHARED, regFd, (off_t)start);
        if (map == MAP_FAILED) {
            fprintf(stderr, "QNNTRACE map %d errno %d\n", regFd, errno);
            return;
        }
        fd = regFd;
        struct dma_buf_sync sync = { DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ };
        ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
        data = (const char *)map + (offset - start);
    }
    char path[512], name[96];
    snprintf(name, sizeof(name), "%s", t->name ? t->name : "unnamed");
    for (char *c = name; *c; ++c) if (*c == '/' || *c == ' ') *c = '_';
    snprintf(path, sizeof(path), "%s/%03d-%s%u-%s.bin", dir, execution, direction, index, name);
    const int out = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (out >= 0 && data) {
        size_t done = 0;
        while (done < bytes) {
            const ssize_t n = write(out, (const char *)data + done, bytes - done);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) break;
            done += (size_t)n;
        }
        close(out);
    }
    if (map != MAP_FAILED) {
        struct dma_buf_sync sync = { DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ };
        ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
        munmap(map, mapLength);
    }
}

static void describe(int execution, const char *direction, uint32_t index, const Qnn_TensorV1_t *t)
{
    char dims[64];
    shape(t, dims, sizeof(dims));
    float scale = 0;
    int32_t zero = 0;
    if (t->quantizeParams.encodingDefinition == QNN_DEFINITION_DEFINED &&
        t->quantizeParams.quantizationEncoding == QNN_QUANTIZATION_ENCODING_SCALE_OFFSET) {
        scale = t->quantizeParams.scaleOffsetEncoding.scale;
        zero = t->quantizeParams.scaleOffsetEncoding.offset;
    }
    int fd = -1;
    uint64_t offset = 0;
    if (t->memType == QNN_TENSORMEMTYPE_MEMHANDLE) {
        pthread_mutex_lock(&lock);
        const struct registration *r = lookup(t->memHandle);
        if (r) { fd = r->fd; offset = r->offset; }
        pthread_mutex_unlock(&lock);
    }
    fprintf(stderr, "QNNTRACE exec %d %s%u %s %s type %#x mem %d fd %d offset %llu scale %g offset %d\n",
            execution, direction, index, t->name ? t->name : "?", dims, t->dataType, t->memType, fd,
            (unsigned long long)offset, scale, zero);
}

static Qnn_ErrorHandle_t graphExecute(Qnn_GraphHandle_t graph, const Qnn_Tensor_t *inputs, uint32_t inputCount,
                                      Qnn_Tensor_t *outputs, uint32_t outputCount, Qnn_ProfileHandle_t profile,
                                      Qnn_SignalHandle_t signal)
{
    const int execution = atomic_fetch_add(&executions, 1);
    if (execution < 400) {
        for (uint32_t i = 0; i < inputCount; ++i) describe(execution, "in", i, &inputs[i].v1);
        for (uint32_t i = 0; i < outputCount; ++i) describe(execution, "out", i, &outputs[i].v1);
    }
    const Qnn_ErrorHandle_t result = realExecute(graph, inputs, inputCount, outputs, outputCount, profile, signal);
    if (execution < 400) fprintf(stderr, "QNNTRACE exec %d result %#llx\n", execution, (unsigned long long)result);
    const char *want = getenv("APS_QNN_DUMP_SHAPE");
    const int limit = getenv("APS_QNN_DUMP") ? atoi(getenv("APS_QNN_DUMP")) : 4;
    if (want && outputCount) {
        char dims[64];
        shape(&outputs[0].v1, dims, sizeof(dims));
        if (!strcmp(dims, want) && atomic_fetch_add(&dumped, 1) < limit) {
            for (uint32_t i = 0; i < inputCount; ++i) dumpTensor(execution, "in", i, &inputs[i].v1);
            for (uint32_t i = 0; i < outputCount; ++i) dumpTensor(execution, "out", i, &outputs[i].v1);
        }
    }
    return result;
}

Qnn_ErrorHandle_t QnnInterface_getProviders(const QnnInterface_t ***providerList, uint32_t *numProviders)
{
    static Qnn_ErrorHandle_t (*real)(const QnnInterface_t ***, uint32_t *);
    if (!real) {
        void *backend = dlopen("libQnnHtq.so", RTLD_NOW);
        real = backend ? dlsym(backend, "QnnInterface_getProviders") : NULL;
        if (!real) {
            fprintf(stderr, "QNNTRACE fatal: %s\n", dlerror());
            abort();
        }
    }
    const QnnInterface_t **list = NULL;
    uint32_t count = 0;
    const Qnn_ErrorHandle_t result = real(&list, &count);
    if (result != QNN_SUCCESS || !list) return result;
    if (count > 4) count = 4;
    for (uint32_t i = 0; i < count; ++i) {
        wrapped[i] = *list[i];
        realExecute = list[i]->V.graphExecute;
        realRegister = list[i]->V.memRegister;
        wrapped[i].V.graphExecute = graphExecute;
        wrapped[i].V.memRegister = memRegister;
        wrappedList[i] = &wrapped[i];
        fprintf(stderr, "QNNTRACE provider %s core API %u.%u.%u\n", list[i]->providerName ? list[i]->providerName : "?",
                list[i]->apiVersion.coreApiVersion.major, list[i]->apiVersion.coreApiVersion.minor,
                list[i]->apiVersion.coreApiVersion.patch);
    }
    *providerList = wrappedList;
    *numProviders = count;
    return result;
}
