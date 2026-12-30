// SPDX-License-Identifier: Apache-2.0
/*
 * The provider is compiled with the NDK's libc++ headers (LLVM 19) but runs
 * on the container's libc++.so from Android 13, which predates
 * __libcpp_verbose_abort, the function newer headers call when a check
 * fails (an out-of-range string length, a bad regex). libc++ lets programs
 * supply it, so it is defined here, logged the platform's way.
 */
#include <__verbose_abort>
#include <android/log.h>

#include <cstdarg>
#include <cstdlib>

namespace std {
inline namespace __1 {

void __libcpp_verbose_abort(const char* format, ...) {
    va_list args;
    va_start(args, format);
    __android_log_vprint(ANDROID_LOG_FATAL, "libc++", format, args);
    va_end(args);
    abort();
}

}  // namespace __1
}  // namespace std
