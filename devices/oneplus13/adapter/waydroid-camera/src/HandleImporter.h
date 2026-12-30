/*
 * Copyright (C) 2017 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/*
 * omarchy-mobile (devices/oneplus13/adapter/waydroid-camera): AOSP's
 * camera/common/default HandleImporter on AHardwareBuffer instead of the HIDL
 * gralloc mapper, for a provider built with the NDK against Waydroid's
 * container. Buffers are cloned when imported and become AHardwareBuffers at
 * their first lock, when the stream's format and size are known (the import
 * validates them). The lock calls say which format they expect; see
 * HandleImporter.cpp for the fallbacks when gralloc gives no YUV layout.
 */

#ifndef CAMERA_COMMON_1_0_HANDLEIMPORTED_H
#define CAMERA_COMMON_1_0_HANDLEIMPORTED_H

#include <android/hardware_buffer.h>
#include <cutils/native_handle.h>
#include <system/graphics.h>

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace android {
namespace hardware {
namespace camera {
namespace common {
namespace helper {

class HandleImporter {
  public:
    HandleImporter() = default;

    // Clones the handle in place (its fds are dup'ed: the caller keeps the
    // original). Returns false and sets handle to nullptr on failure.
    bool importBuffer(buffer_handle_t& handle);
    void freeBuffer(buffer_handle_t handle);
    bool importFence(const native_handle_t* handle, int& fd) const;
    void closeFence(int fd) const;

    // Locks a BLOB buffer of size bytes. Assumes acquire fences were waited for.
    void* lock(buffer_handle_t& buf, uint64_t cpuUsage, size_t size);

    // Locks a YUV buffer (YCBCR_420_888 or YV12) of width x height. A zeroed
    // layout means failure.
    android_ycbcr lockYCbCr(buffer_handle_t& buf, uint64_t cpuUsage, int32_t format,
                            uint32_t width, uint32_t height);

    // Locks a one-plane RGBA_8888 buffer; *strideBytes is its row stride.
    void* lockRgba(buffer_handle_t& buf, uint64_t cpuUsage, uint32_t width, uint32_t height,
                   uint32_t* strideBytes);

    int unlock(buffer_handle_t& buf);  // returns release fence

  private:
    AHardwareBuffer* bufferLocked(buffer_handle_t handle, uint32_t width, uint32_t height,
                                  uint32_t format, uint64_t usage);

    std::mutex mLock;
    std::unordered_map<buffer_handle_t, AHardwareBuffer*> mBuffers;
    std::unordered_set<buffer_handle_t> mRefused;  // gralloc would not import: not retried
    std::unordered_set<buffer_handle_t> mNoPlanes;  // YUV buffers gralloc gives no layout for
    bool mWarnedSynthetic = false;  // logged once that a YUV layout was laid over plain memory
};

}  // namespace helper

// NOTE: Deprecated namespace. This namespace should no longer be used for the following symbols
namespace V1_0::helper {
// Export symbols to the old namespace to preserve compatibility
typedef android::hardware::camera::common::helper::HandleImporter HandleImporter;
}  // namespace V1_0::helper

}  // namespace common
}  // namespace camera
}  // namespace hardware
}  // namespace android

#endif  // CAMERA_COMMON_1_0_HANDLEIMPORTED_H
