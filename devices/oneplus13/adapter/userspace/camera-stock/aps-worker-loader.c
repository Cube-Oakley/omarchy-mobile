// SPDX-License-Identifier: MIT
// Standalone APS worker only. Route the core and vendor-origin sphal loads to
// a configured namespace, keeping their Binder/graphics ABI separate from ART.
#include <android/dlext.h>
#include <dlfcn.h>
#include <jni.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct android_namespace_t *aps_namespace;
static pthread_once_t once = PTHREAD_ONCE_INIT;
extern int aps_rpc_map_trace(void *library);

static void fail(const char *message)
{
    const char *detail = dlerror();
    fprintf(stderr, "APS worker: %s%s%s\n", message, detail ? ": " : "", detail ? detail : "");
    _exit(70);
}

static void *required(void *library, const char *symbol)
{
    void *result = dlsym(library, symbol);
    if (!result) fail(symbol);
    return result;
}

static void setup(void)
{
    void *loader = dlopen("libdl_android.so", RTLD_NOW);
    if (!loader) fail("load libdl_android");
    struct android_namespace_t *(*get_namespace)(const char *) =
        (struct android_namespace_t *(*)(const char *))required(loader, "android_get_exported_namespace");
    aps_namespace = get_namespace("omarchy_aps");
    if (!aps_namespace) fail("missing omarchy_aps linker namespace");
    android_dlextinfo ext = { .flags = ANDROID_DLEXT_USE_NAMESPACE, .library_namespace = aps_namespace };
    void *gpu = NULL;
    const char *drm = getenv("APS_STOCK_DRM");
    if (drm && !strcmp(drm, "1")) {
        // Load the adapter in APS's namespace; defer libgsl initialization
        // until the vendor shim supplies stock's properties/Binder compatibility.
        gpu = android_dlopen_ext("/data/local/omarchy-aps/cltrace/aps-gsl-drm-probe.so",
                                 RTLD_NOW | RTLD_GLOBAL, &ext);
        if (!gpu) fail("load private stock DRM compatibility");
    }
    // DF_1_GLOBAL is required, not just RTLD_GLOBAL. The Binder dependency must
    // be in the shim's local group so its RTLD_NEXT lookups find the vendor bus.
    void *shim = android_dlopen_ext("/data/local/omarchy-aps/aps-vendor-shim.so",
                                    RTLD_NOW | RTLD_GLOBAL, &ext);
    if (!shim) fail("load private vendor shim");
    if (!android_dlopen_ext("/data/local/omarchy-aps/aps-cxx-shim.so", RTLD_NOW | RTLD_GLOBAL, &ext)) {
        fail("load private C++ shim");
    }
    if (gpu) ((void (*)(void))required(gpu, "aps_gsl_drm_initialize"))();
    bool (*set_pool_size)(unsigned) = (bool (*)(unsigned))required(shim, "ABinderProcess_setThreadPoolMaxThreadCount");
    void (*start_pool)(void) = (void (*)(void))required(shim, "ABinderProcess_startThreadPool");
    if (!set_pool_size(4)) fail("configure vendor Binder thread pool");
    start_pool();
    void *(*check_service)(const char *) = (void *(*)(const char *))required(shim, "AServiceManager_checkService");
    void (*release)(void *) = (void (*)(void *))required(shim, "AIBinder_decStrong");
    const char *services[] = {
        "android.hardware.graphics.allocator.IAllocator/default",
        "vendor.qti.hardware.camera.offlinecamera.IOfflineCameraService/default"
    };
    for (size_t i = 0; i < sizeof(services) / sizeof(services[0]); ++i) {
        void *service = check_service(services[i]);
        if (!service) fail(services[i]);
        release(service);
    }
    fputs("APS worker: vendor Binder pool started; allocator and offline service found\n", stderr);
    const char *rpc_trace = getenv("APS_RPC_MAP_TRACE");
    if (rpc_trace && !strcmp(rpc_trace, "1")) {
        void *rpc = android_dlopen_ext("/vendor/lib64/libcdsprpc.so", RTLD_NOW, &ext);
        if (!rpc || aps_rpc_map_trace(rpc)) fail("install stock RPC mapping observer");
    }
    // All handles stay live until process exit: APS owns asynchronous threads.
}

// Used by the buffer transport verifier in this same worker library.
__attribute__((visibility("hidden"))) void *aps_worker_library(const char *path)
{
    pthread_once(&once, setup);
    android_dlextinfo ext = { .flags = ANDROID_DLEXT_USE_NAMESPACE, .library_namespace = aps_namespace };
    return android_dlopen_ext(path, RTLD_NOW, &ext);
}

JNIEXPORT void JNICALL Java_org_omarchy_camera_ApsSdkProbe_awaitOdnnShutdown(
        JNIEnv *env, jclass type, jint expected_unloads)
{
    (void)type;
    void *shim = aps_worker_library("/data/local/omarchy-aps/aps-vendor-shim.so");
    if (!shim) fail("load lifetime observer");
    int (*await)(unsigned, unsigned) = (int (*)(unsigned, unsigned))required(shim, "aps_worker_await_odnn");
    if (await((unsigned)expected_unloads, 25000)) {
        jclass error = (*env)->FindClass(env, "java/lang/IllegalStateException");
        if (error) (*env)->ThrowNew(env, error, "ODNN shutdown did not complete");
    }
}

JNIEXPORT void JNICALL Java_org_omarchy_camera_ApsProcessProbe_enableDecisionTrace(
        JNIEnv *env, jclass type)
{
    (void)env;
    (void)type;
    const char *enabled = getenv("APS_DECISION_TRACE");
    if (!enabled || strcmp(enabled, "1")) fail("decision trace was not requested");
    // The runner pins this library's hash. Its exported logging selector is
    // a four-byte int. Set it after initialization, before any preview calls:
    // initPropertyInfo treats missing SELinux as enforcing and otherwise
    // resets it. Do not change SELinux, g_PropEnableFlag or algorithm overrides.
    void *library = aps_worker_library("/odm/lib64/libAlgoInterface.so");
    if (!library) fail("load decision trace library");
    int *mode = required(library, "g_debugPreviewDecisionJsonTreeMode");
    if (*mode != 0 && *mode != 1) fail("unexpected decision trace mode");
    fprintf(stderr, "APS decision trace: logging selector %d -> 1 after init\n", *mode);
    *mode = 1;
}

void *android_load_sphal_library(const char *path, int flags)
{
    Dl_info caller = {0};
    dladdr(__builtin_return_address(0), &caller);
    bool vendor = caller.dli_fname &&
        (!strncmp(caller.dli_fname, "/odm/", 5) || !strncmp(caller.dli_fname, "/vendor/", 8));
    bool core = path && (!strcmp(path, "libAlgoProcess.so") || !strcmp(path, "/odm/lib64/libAlgoProcess.so"));
    const char *drm = getenv("APS_STOCK_DRM");
    // libEGL is a system library even inside APS. Its vendor driver must use
    // the same GSL instance as OpenCL; the default sphal namespace would load
    // a second, unadapted DRM backend and a different Binder service bus.
    bool stock_gpu = drm && !strcmp(drm, "1") && path &&
        (!strcmp(path, "/vendor/lib64/egl/libEGL_adreno.so") ||
         !strcmp(path, "/vendor/lib64/egl/libGLESv2_adreno.so") ||
         !strcmp(path, "/vendor/lib64/egl/libGLESv1_CM_adreno.so"));
    if (path && (core || vendor || stock_gpu)) {
        pthread_once(&once, setup);
        android_dlextinfo ext = { .flags = ANDROID_DLEXT_USE_NAMESPACE, .library_namespace = aps_namespace };
        void *library = android_dlopen_ext(path, flags, &ext);
        if (!library && core) fail("load APS core");
        // Do not consume dlerror for optional plugin failures; stock handles them.
        if (library) fprintf(stderr, "APS worker: loaded %s\n", path);
        return library;
    }
    void *(*original)(const char *, int) =
        (void *(*)(const char *, int))required(RTLD_NEXT, "android_load_sphal_library");
    return original(path, flags);
}
