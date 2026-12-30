// SPDX-License-Identifier: MIT
#include "aps-capture-transfer.h"
#include <android/dlext.h>
#include <android/hardware_buffer.h>
#include <android/hardware_buffer_jni.h>
#include <dlfcn.h>
#include <jni.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

JNIEXPORT jobject JNICALL Java_org_omarchy_camera_ApsFrameInput_importShared(
        JNIEnv *env, jclass type, jstring path, jint frame, jint exposure, jlong timestamp,
        jint width, jint height, jint format)
{
    (void)type;
    int fd = -1;
    jobject result = NULL;
    AHardwareBuffer *buffer = NULL;
    // Import/mapper operations must use APS's vendor Binder namespace, just
    // like the existing pixel importer. JNI conversion stays on ART's side.
    void *loader = dlopen("libdl_android.so", RTLD_NOW);
    struct android_namespace_t *(*get_namespace)(const char *) =
        loader ? dlsym(loader, "android_get_exported_namespace") : NULL;
    struct android_namespace_t *space = get_namespace ? get_namespace("omarchy_aps") : NULL;
    android_dlextinfo ext = {.flags = ANDROID_DLEXT_USE_NAMESPACE, .library_namespace = space};
    void *native = space ? android_dlopen_ext("/system/lib64/libnativewindow.so", RTLD_NOW, &ext) : NULL;
    void *android = dlopen("libandroid.so", RTLD_NOW);
    __typeof__(&AHardwareBuffer_recvHandleFromUnixSocket) receive = native ? dlsym(native, "AHardwareBuffer_recvHandleFromUnixSocket") : NULL;
    __typeof__(&AHardwareBuffer_release) release = native ? dlsym(native, "AHardwareBuffer_release") : NULL;
    __typeof__(&AHardwareBuffer_describe) describe = native ? dlsym(native, "AHardwareBuffer_describe") : NULL;
    __typeof__(&AHardwareBuffer_getId) get_id = native ? dlsym(native, "AHardwareBuffer_getId") : NULL;
    __typeof__(&AHardwareBuffer_toHardwareBuffer) to_java = android ? dlsym(android, "AHardwareBuffer_toHardwareBuffer") : NULL;
    const char *name = path ? (*env)->GetStringUTFChars(env, path, NULL) : NULL;
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    if (!receive || !release || !describe || !get_id || !to_java || !name ||
        strlen(name) >= sizeof(address.sun_path) || frame < 0 || timestamp <= 0 ||
        (exposure != 0 && exposure != 2) || (format != 32 && format != 37)) goto done;
    strcpy(address.sun_path, name);
    fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct timeval timeout = {2, 0};
    if (fd < 0 || setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) ||
        connect(fd, (struct sockaddr *)&address, sizeof(address))) goto done;
    struct ucred peer; socklen_t size = sizeof(peer);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) || size != sizeof(peer) || peer.uid != getuid()) goto done;
    struct ApsCaptureRequest request = {1, (uint32_t)frame, (uint32_t)exposure, 0, timestamp};
    struct ApsCaptureReply reply = {0};
    if (send(fd, &request, sizeof(request), MSG_NOSIGNAL) != sizeof(request) ||
        recv(fd, &reply, sizeof(reply), MSG_WAITALL) != sizeof(reply) || reply.reserved ||
        reply.width != (uint32_t)width || reply.height != (uint32_t)height || reply.format != (uint32_t)format ||
        receive(fd, &buffer) || !buffer) goto done;
    AHardwareBuffer_Desc desc = {0}; uint64_t id = 0;
    describe(buffer, &desc);
    if (desc.width != reply.width || desc.height != reply.height || desc.format != reply.format ||
        desc.layers != 1 || get_id(buffer, &id) || id != reply.buffer_id) goto done;
    result = to_java(env, buffer);
    if (result) fprintf(stdout, "APS_SHARED_BUFFER\t%d\t%d\t%lld\t%llu\n", frame, exposure,
                        (long long)timestamp, (unsigned long long)id);
done:
    if (buffer && release) release(buffer);
    if (fd >= 0) close(fd);
    if (name) (*env)->ReleaseStringUTFChars(env, path, name);
    if (!result && !(*env)->ExceptionCheck(env)) {
        jclass exception = (*env)->FindClass(env, "java/lang/IllegalStateException");
        if (exception) (*env)->ThrowNew(env, exception, "shared capture buffer import failed");
    }
    return result;
}
