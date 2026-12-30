// SPDX-License-Identifier: MIT
// Standalone ART host only. Stock scheduling hints require an app Context;
// APSClient.connect otherwise throws an NPE which the vendor JNI ignores.
// All image, metadata, JVM-attach and buffer callbacks stay in stock JNI.
#include <dlfcn.h>
#include <jni.h>
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>

#define CALLBACK "_ZN16JNICameraContext10onTransactEP7_JNIEnvP8_jobjectiS3_S3_"
typedef int (*callback_fn)(void *, JNIEnv *, jobject, int, jobject, jobject);
static callback_fn original;
static pthread_once_t once = PTHREAD_ONCE_INIT;

static void resolve(void)
{
    void *lib = dlopen("/system_ext/lib64/libAPSClient-cmd-jni-extension.oplus.so",
                       RTLD_NOW | RTLD_NOLOAD);
    if (lib) original = (callback_fn)dlsym(lib, CALLBACK);
    if (!original) {
        fputs("APS SDK shim: stock callback symbol unavailable\n", stderr);
        _exit(70);
    }
    // Keep this reference for the process lifetime: callbacks run on APS threads.
}

int aps_sdk_callback(void *, JNIEnv *, jobject, int, jobject, jobject) __asm__(CALLBACK);
int aps_sdk_callback(void *self, JNIEnv *env, jobject object, int code, jobject in, jobject out)
{
    if (code == 11) return 0; // SET_UX_THREAD: use normal Linux scheduling.
    pthread_once(&once, resolve);
    return original(self, env, object, code, in, out);
}
