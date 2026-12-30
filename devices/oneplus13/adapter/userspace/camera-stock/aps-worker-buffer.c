// SPDX-License-Identifier: MIT
// Verify the public HardwareBuffer C/JNI boundary between the vendor namespace
// and ART before using it to transport actual camera frames. No private C++
// object layout is assumed. This is a transport test, not APS image processing.
#include <android/hardware_buffer.h>
#include <android/hardware_buffer_jni.h>
#include <dlfcn.h>
#include <errno.h>
#include <jni.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <system/camera_metadata.h>
#include <system/camera_vendor_tags.h>

extern void *aps_worker_library(const char *path);

struct buffer_api {
    __typeof__(&AHardwareBuffer_allocate) allocate;
    __typeof__(&AHardwareBuffer_release) release;
    __typeof__(&AHardwareBuffer_describe) describe;
    __typeof__(&AHardwareBuffer_lockPlanes) lock;
    __typeof__(&AHardwareBuffer_unlock) unlock;
    __typeof__(&AHardwareBuffer_toHardwareBuffer) to_java;
    __typeof__(&AHardwareBuffer_fromHardwareBuffer) from_java;
};

static void error(JNIEnv *env, const char *message)
{
    if (!(*env)->ExceptionCheck(env)) {
        jclass type = (*env)->FindClass(env, "java/lang/IllegalStateException");
        if (type) (*env)->ThrowNew(env, type, message);
    }
}

struct provider_tag { uint32_t id; int type; char *section, *name; };
static struct provider_tag *provider_tags;
static int provider_count;
static int tag_compare(const void *a, const void *b)
{
    uint32_t x = ((const struct provider_tag *)a)->id, y = ((const struct provider_tag *)b)->id;
    return (x > y) - (x < y);
}
static const struct provider_tag *lookup(uint32_t id)
{
    struct provider_tag key = { .id = id };
    return bsearch(&key, provider_tags, (size_t)provider_count, sizeof(*provider_tags), tag_compare);
}
static int tag_count(const vendor_tag_ops_t *ops) { (void)ops; return provider_count; }
static void tag_all(const vendor_tag_ops_t *ops, uint32_t *out)
{ (void)ops; for (int i = 0; i < provider_count; ++i) out[i] = provider_tags[i].id; }
static const char *tag_section(const vendor_tag_ops_t *ops, uint32_t id)
{ (void)ops; const struct provider_tag *tag = lookup(id); return tag ? tag->section : NULL; }
static const char *tag_name(const vendor_tag_ops_t *ops, uint32_t id)
{ (void)ops; const struct provider_tag *tag = lookup(id); return tag ? tag->name : NULL; }
static int tag_type(const vendor_tag_ops_t *ops, uint32_t id)
{ (void)ops; const struct provider_tag *tag = lookup(id); return tag ? tag->type : -1; }
static vendor_tag_ops_t provider_ops = {
    .get_tag_count = tag_count, .get_all_tags = tag_all, .get_section_name = tag_section,
    .get_tag_name = tag_name, .get_tag_type = tag_type
};

JNIEXPORT void JNICALL Java_org_omarchy_camera_ApsFrameInput_registerVendorTypes(
        JNIEnv *env, jclass cls, jintArray ids, jintArray types, jobjectArray names)
{
    (void)cls;
    if (provider_tags || !ids || !types || !names) { error(env, "invalid/repeated vendor registration"); return; }
    jsize count = (*env)->GetArrayLength(env, ids);
    if (count < 1 || count > 16384 || (*env)->GetArrayLength(env, types) != count ||
            (*env)->GetArrayLength(env, names) != count) { error(env, "invalid vendor tag arrays"); return; }
    struct provider_tag *tags = calloc((size_t)count, sizeof(*tags));
    if (!tags) { error(env, "allocate vendor types"); return; }
    bool ok = true;
    for (jsize i = 0; i < count && ok; ++i) {
        jint id, type;
        (*env)->GetIntArrayRegion(env, ids, i, 1, &id);
        (*env)->GetIntArrayRegion(env, types, i, 1, &type);
        jstring name = (*env)->GetObjectArrayElement(env, names, i);
        if (!name || (*env)->ExceptionCheck(env)) { ok = false; break; }
        const char *text = (*env)->GetStringUTFChars(env, name, NULL);
        if (text) {
            size_t size = strlen(text);
            if (size > 0 && size <= 1024) tags[i].section = strdup(text);
            (*env)->ReleaseStringUTFChars(env, name, text);
        }
        (*env)->DeleteLocalRef(env, name);
        if (!tags[i].section || (uint32_t)id < CAMERA_METADATA_VENDOR_TAG_BOUNDARY || type < 0 || type >= NUM_TYPES) {
            ok = false; break;
        }
        char *dot = strrchr(tags[i].section, '.');
        if (!dot || dot == tags[i].section || !dot[1]) { ok = false; break; }
        *dot = 0; tags[i].name = dot + 1; tags[i].id = (uint32_t)id; tags[i].type = type;
    }
    if (ok) {
        qsort(tags, (size_t)count, sizeof(*tags), tag_compare);
        for (int i = 1; i < count; ++i) if (tags[i - 1].id == tags[i].id) ok = false;
    }
    if (!ok) {
        for (int i = 0; i < count; ++i) free(tags[i].section);
        free(tags); error(env, "invalid provider vendor types"); return;
    }
    // Immutable process-lifetime callbacks; APS contains static copies of the
    // metadata C library, independently of ART and libcamera_metadata.so.
    provider_tags = tags; provider_count = count;
    const char *libraries[] = { "/odm/lib64/libAlgoProcess.so", "/odm/lib64/libAlgoInterface.so",
        "/system/lib64/libcamera_metadata.so", "/vendor/lib64/libcamera_metadata.so" };
    for (size_t i = 0; i < sizeof(libraries) / sizeof(libraries[0]); ++i) {
        void *library = aps_worker_library(libraries[i]);
        if (!library) { error(env, "load vendor metadata registration target"); return; }
        int (*set)(const vendor_tag_ops_t *) = dlsym(library, "set_camera_metadata_vendor_ops");
        int (*get)(uint32_t) = dlsym(library, "get_camera_metadata_tag_type");
        if (!set || !get || set(&provider_ops)) { error(env, "install provider vendor types"); return; }
        for (int j = 0; j < provider_count; ++j) if (get(tags[j].id) != tags[j].type) {
            error(env, "vendor metadata type verification failed"); return;
        }
        fprintf(stderr, "APS metadata: %d provider types verified in %s\n", provider_count, libraries[i]);
    }
}

static bool load(JNIEnv *env, struct buffer_api *api)
{
    void *nativewindow = aps_worker_library("/system/lib64/libnativewindow.so");
    // JNI conversion belongs to ART's system side, allocation/locking to APS.
    void *android = dlopen("libandroid.so", RTLD_NOW);
    if (!nativewindow || !android) { error(env, "load HardwareBuffer libraries"); return false; }
#define GET(field, library, symbol) api->field = (__typeof__(api->field))dlsym(library, symbol)
    GET(allocate, nativewindow, "AHardwareBuffer_allocate");
    GET(release, nativewindow, "AHardwareBuffer_release");
    GET(describe, nativewindow, "AHardwareBuffer_describe");
    GET(lock, nativewindow, "AHardwareBuffer_lockPlanes");
    GET(unlock, nativewindow, "AHardwareBuffer_unlock");
    GET(to_java, android, "AHardwareBuffer_toHardwareBuffer");
    GET(from_java, android, "AHardwareBuffer_fromHardwareBuffer");
#undef GET
    if (!api->allocate || !api->release || !api->describe || !api->lock ||
        !api->unlock || !api->to_java || !api->from_java) {
        error(env, "missing HardwareBuffer API"); return false;
    }
    return true;
}

static jintArray metadata_values(JNIEnv *env, jbyteArray bytes, jint tag, int expected_type)
{
    if (!bytes) { error(env, "missing metadata bytes"); return NULL; }
    jsize size = (*env)->GetArrayLength(env, bytes);
    if (size < 48 || size > 4 * 1024 * 1024 || size % 8) {
        error(env, "invalid metadata size"); return NULL;
    }
    void *library = aps_worker_library("/system/lib64/libcamera_metadata.so");
    if (!library) { error(env, "load camera metadata library"); return NULL; }
    __typeof__(&allocate_copy_camera_metadata_checked) copy = dlsym(library, "allocate_copy_camera_metadata_checked");
    __typeof__(&find_camera_metadata_ro_entry) find = dlsym(library, "find_camera_metadata_ro_entry");
    __typeof__(&free_camera_metadata) release = dlsym(library, "free_camera_metadata");
    if (!copy || !find || !release) { error(env, "missing camera metadata API"); return NULL; }
    void *aligned = malloc((size_t)size);
    if (!aligned) { error(env, "metadata allocation failed"); return NULL; }
    (*env)->GetByteArrayRegion(env, bytes, 0, size, aligned);
    camera_metadata_t *metadata = NULL;
    if (!(*env)->ExceptionCheck(env)) metadata = copy(aligned, (size_t)size);
    free(aligned);
    if (!metadata) { error(env, "invalid native metadata structure"); return NULL; }
    camera_metadata_ro_entry_t entry;
    jintArray result = NULL;
    if (find(metadata, (uint32_t)tag, &entry) || entry.type != expected_type || entry.count < 1 || entry.count > 32) {
        error(env, "missing metadata entry or wrong expected type/count");
    } else {
        jint values[32];
        for (size_t i = 0; i < entry.count; ++i)
            values[i] = expected_type == TYPE_BYTE ? entry.data.u8[i] : entry.data.i32[i];
        result = (*env)->NewIntArray(env, (jsize)entry.count);
        if (result) (*env)->SetIntArrayRegion(env, result, 0, (jsize)entry.count, values);
    }
    release(metadata);
    return result;
}

JNIEXPORT jintArray JNICALL Java_org_omarchy_camera_ApsFrameInput_metadataInts(
        JNIEnv *env, jclass type, jbyteArray bytes, jint tag)
{
    (void)type;
    return metadata_values(env, bytes, tag, TYPE_INT32);
}

JNIEXPORT jintArray JNICALL Java_org_omarchy_camera_ApsFrameInput_metadataBytes(
        JNIEnv *env, jclass type, jbyteArray bytes, jint tag)
{
    (void)type;
    return metadata_values(env, bytes, tag, TYPE_BYTE);
}


static bool pixels(JNIEnv *env, struct buffer_api *api, AHardwareBuffer *buffer, bool write)
{
    AHardwareBuffer_Desc desc = {0};
    api->describe(buffer, &desc);
    bool yuv = desc.format == AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420;
    if (desc.width != 64 || desc.height != 48 || desc.layers != 1 ||
        (!yuv && desc.format != AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM)) {
        error(env, "HardwareBuffer description changed across JNI"); return false;
    }
    AHardwareBuffer_Planes planes = {0};
    int rc = api->lock(buffer, write ? AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN :
                       AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, NULL, &planes);
    if (rc != 0) {
        fprintf(stderr, "APS buffer: lockPlanes rc=%d\n", rc);
        error(env, "HardwareBuffer CPU mapping failed"); return false;
    }
    bool ok = planes.planeCount == (yuv ? 3u : 1u);
    for (uint32_t p = 0; ok && p < planes.planeCount; ++p) {
        uint32_t width = yuv && p ? desc.width / 2 : desc.width;
        uint32_t height = yuv && p ? desc.height / 2 : desc.height;
        uint32_t channels = yuv ? 1 : 4;
        AHardwareBuffer_Plane *plane = &planes.planes[p];
        if (!plane->data || plane->pixelStride < channels ||
            plane->rowStride < (width - 1) * plane->pixelStride + channels) { ok = false; break; }
        for (uint32_t y = 0; ok && y < height; ++y) {
            for (uint32_t x = 0; ok && x < width; ++x) {
                uint8_t *pixel = (uint8_t *)plane->data + y * plane->rowStride + x * plane->pixelStride;
                for (uint32_t c = 0; c < channels; ++c) {
                    uint8_t expected = (uint8_t)(17 * p + x + 3 * y + 7 * c);
                    if (write) pixel[c] = expected;
                    else if (pixel[c] != expected) { ok = false; break; }
                }
            }
        }
    }
    int fence = -1;
    if (api->unlock(buffer, &fence) != 0) ok = false;
    if (fence >= 0) {
        struct pollfd event = { .fd = fence, .events = POLLIN };
        int ready;
        do { ready = poll(&event, 1, 3000); } while (ready < 0 && errno == EINTR);
        if (ready != 1 || !(event.revents & POLLIN) || (event.revents & (POLLERR | POLLNVAL))) ok = false;
        close(fence);
    }
    if (!ok) error(env, "HardwareBuffer plane layout, fence or pixel verification failed");
    return ok;
}

JNIEXPORT jobject JNICALL Java_org_omarchy_camera_ApsSdkProbe_allocateTestBuffer(
        JNIEnv *env, jclass type, jboolean yuv)
{
    (void)type;
    struct buffer_api api;
    if (!load(env, &api)) return NULL;
    AHardwareBuffer_Desc desc = {
        .width = 64, .height = 48, .layers = 1,
        .format = yuv ? AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420 : AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
        .usage = AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN
    };
    AHardwareBuffer *buffer = NULL;
    int rc = api.allocate(&desc, &buffer);
    if (rc != 0 || !buffer) {
        fprintf(stderr, "APS buffer: allocate rc=%d format=%u\n", rc, desc.format);
        error(env, "vendor HardwareBuffer allocation failed"); return NULL;
    }
    jobject result = pixels(env, &api, buffer, true) ? api.to_java(env, buffer) : NULL;
    api.release(buffer); // Java owns its own reference after toHardwareBuffer.
    if (!result) error(env, "HardwareBuffer conversion to Java failed");
    return result;
}

JNIEXPORT void JNICALL Java_org_omarchy_camera_ApsSdkProbe_verifyTestBuffer(
        JNIEnv *env, jclass type, jobject object)
{
    (void)type;
    struct buffer_api api;
    if (!load(env, &api)) return;
    AHardwareBuffer *buffer = api.from_java(env, object); // Borrowed; Java retains ownership.
    if (!buffer) { error(env, "HardwareBuffer conversion from Java failed"); return; }
    pixels(env, &api, buffer, false);
}

// Canonical I420, packed RAW10 and little-endian RAW16 are diagnostic interchange formats only. The destination is a real
// vendor allocation, whose actual mapper row/pixel strides determine storage.
static bool copy_frame(JNIEnv *env, struct buffer_api *api, AHardwareBuffer *buffer,
                 jbyteArray array, bool write)
{
    AHardwareBuffer_Desc desc = {0};
    api->describe(buffer, &desc);
    const bool raw16 = desc.format == 32;
    const bool raw = raw16 || desc.format == 37;
    if ((!raw && desc.format != AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420) || desc.layers != 1 ||
        (raw && desc.width % 4) ||
        desc.width < 2 || desc.height < 2 || desc.width > 4096 || desc.height > 4096 ||
        (desc.width & 1) || (desc.height & 1) || desc.width * desc.height > 4096 * 3072 ||
        !array || (*env)->GetArrayLength(env, array) != (jsize)(desc.width * desc.height * (raw16 ? 8 : raw ? 5 : 6) / 4)) {
        error(env, "invalid frame buffer or array dimensions"); return false;
    }
    jbyte *bytes = (*env)->GetByteArrayElements(env, array, NULL);
    if (!bytes) return false;
    AHardwareBuffer_Planes planes = {0};
    int rc = api->lock(buffer, write ? AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN :
                       AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, NULL, &planes);
    if (rc) {
        (*env)->ReleaseByteArrayElements(env, array, bytes, JNI_ABORT);
        error(env, "camera buffer mapping failed"); return false;
    }
    bool ok = planes.planeCount == (raw ? 1u : 3u);
    size_t offset = 0;
    if (raw && ok) {
        const AHardwareBuffer_Plane *plane = &planes.planes[0];
        size_t row_bytes = raw16 ? desc.width * 2 : desc.width / 4 * 5;
        ok = plane->data && plane->pixelStride == (raw16 ? 2u : 0u) && plane->rowStride >= row_bytes;
        for (uint32_t y = 0; ok && y < desc.height; ++y) {
            uint8_t *row = (uint8_t *)plane->data + y * plane->rowStride;
            if (write) memcpy(row, bytes + offset, row_bytes);
            else memcpy(bytes + offset, row, row_bytes);
            offset += row_bytes;
        }
    }
    for (unsigned p = 0; !raw && ok && p < 3; ++p) {
        unsigned width = desc.width / (p ? 2 : 1), height = desc.height / (p ? 2 : 1);
        AHardwareBuffer_Plane *plane = &planes.planes[p];
        if (!plane->data || !plane->pixelStride || plane->rowStride < (width - 1) * plane->pixelStride + 1) {
            ok = false; break;
        }
        for (unsigned y = 0; y < height; ++y) {
            for (unsigned x = 0; x < width; ++x) {
                uint8_t *pixel = (uint8_t *)plane->data + y * plane->rowStride + x * plane->pixelStride;
                if (write) *pixel = (uint8_t)bytes[offset++];
                else bytes[offset++] = (jbyte)*pixel;
            }
        }
    }
    int fence = -1;
    if (api->unlock(buffer, &fence)) ok = false;
    if (fence >= 0) {
        struct pollfd event = { .fd = fence, .events = POLLIN };
        int ready;
        do { ready = poll(&event, 1, 3000); } while (ready < 0 && errno == EINTR);
        if (ready != 1 || !(event.revents & POLLIN) || (event.revents & (POLLERR | POLLNVAL))) ok = false;
        close(fence);
    }
    (*env)->ReleaseByteArrayElements(env, array, bytes, write || !ok ? JNI_ABORT : 0);
    if (!ok) error(env, "camera buffer planes or fence invalid");
    return ok;
}

JNIEXPORT jobject JNICALL Java_org_omarchy_camera_ApsFrameInput_importPixels(
        JNIEnv *env, jclass type, jint width, jint height, jint format, jbyteArray array)
{
    (void)type;
    const bool raw16 = format == 32;
    const bool raw = raw16 || format == 37;
    if ((!raw && format != AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420) || (raw && width % 4) ||
        width < 2 || height < 2 || width > 4096 || height > 4096 ||
        (width & 1) || (height & 1) || width * height > 4096 * 3072 ||
        !array || (*env)->GetArrayLength(env, array) != width * height * (raw16 ? 8 : raw ? 5 : 6) / 4) {
        error(env, "invalid capture dimensions or format"); return NULL;
    }
    struct buffer_api api;
    if (!load(env, &api)) return NULL;
    AHardwareBuffer_Desc desc = {
        .width = (uint32_t)width, .height = (uint32_t)height, .layers = 1,
        .format = (uint32_t)format,
        .usage = AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN | AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN
    };
    AHardwareBuffer *buffer = NULL;
    if (api.allocate(&desc, &buffer) || !buffer) { error(env, "camera buffer allocation failed"); return NULL; }
    jobject object = copy_frame(env, &api, buffer, array, true) ? api.to_java(env, buffer) : NULL;
    api.release(buffer);
    if (!object) error(env, "camera buffer JNI conversion failed");
    return object;
}

JNIEXPORT jbyteArray JNICALL Java_org_omarchy_camera_ApsFrameInput_exportPixels(
        JNIEnv *env, jclass type, jobject object)
{
    (void)type;
    struct buffer_api api;
    if (!object || !load(env, &api)) return NULL;
    AHardwareBuffer *buffer = api.from_java(env, object);
    if (!buffer) { error(env, "camera buffer JNI conversion failed"); return NULL; }
    AHardwareBuffer_Desc desc = {0};
    api.describe(buffer, &desc);
    if (desc.width < 2 || desc.height < 2 || desc.width > 4096 || desc.height > 4096 ||
        desc.width * desc.height > 4096 * 3072) { error(env, "invalid export dimensions"); return NULL; }
    const bool raw16 = desc.format == 32;
    const bool raw = raw16 || desc.format == 37;
    jbyteArray bytes = (*env)->NewByteArray(env, (jsize)(desc.width * desc.height * (raw16 ? 8 : raw ? 5 : 6) / 4));
    return bytes && copy_frame(env, &api, buffer, bytes, false) ? bytes : NULL;
}

JNIEXPORT jintArray JNICALL Java_org_omarchy_camera_ApsFrameInput_yuvLayout(
        JNIEnv *env, jclass type, jobject object)
{
    (void)type;
    struct buffer_api api;
    if (!object || !load(env, &api)) return NULL;
    AHardwareBuffer *buffer = api.from_java(env, object);
    if (!buffer) { error(env, "missing layout buffer"); return NULL; }
    AHardwareBuffer_Desc desc = {0};
    api.describe(buffer, &desc);
    AHardwareBuffer_Planes p = {0};
    if (api.lock(buffer, AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, -1, NULL, &p)) {
        error(env, "map YUV layout"); return NULL;
    }
    // APS's input-size contract describes a contiguous semiplanar allocation.
    // Derive padding from actual mapper plane addresses, never assumed height
    // alignment. Reject planar/separate layouts this diagnostic cannot describe.
    uintptr_t y = (uintptr_t)p.planes[0].data;
    uintptr_t u = (uintptr_t)p.planes[1].data, v = (uintptr_t)p.planes[2].data;
    uintptr_t chroma = u < v ? u : v;
    uint32_t stride = p.planes[0].rowStride;
    bool ok = p.planeCount == 3 && desc.format == AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420 &&
        y && chroma > y && stride >= desc.width && stride <= 8192 &&
        p.planes[0].pixelStride == 1 && p.planes[1].pixelStride == 2 && p.planes[2].pixelStride == 2 &&
        p.planes[1].rowStride == stride && p.planes[2].rowStride == stride &&
        (u > v ? u - v : v - u) == 1 && (chroma - y) % stride == 0 &&
        (chroma - y) / stride >= desc.height && (chroma - y) / stride <= 8192;
    jint values[5] = {(jint)desc.width, (jint)desc.height, (jint)stride,
                     ok ? (jint)((chroma - y) / stride) : 0, u < v ? 12 : 21};
    int fence = -1;
    if (api.unlock(buffer, &fence)) ok = false;
    if (fence >= 0) {
        struct pollfd event = { .fd = fence, .events = POLLIN };
        int ready;
        do { ready = poll(&event, 1, 3000); } while (ready < 0 && errno == EINTR);
        if (ready != 1 || !(event.revents & POLLIN) || (event.revents & (POLLERR | POLLNVAL))) ok = false;
        close(fence);
    }
    if (!ok) { error(env, "unsupported APS semiplanar layout or fence"); return NULL; }
    jintArray result = (*env)->NewIntArray(env, 5);
    if (result) (*env)->SetIntArrayRegion(env, result, 0, 5, values);
    return result;
}
