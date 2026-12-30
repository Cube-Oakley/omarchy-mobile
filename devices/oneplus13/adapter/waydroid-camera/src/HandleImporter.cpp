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
 * omarchy-mobile: HandleImporter on AHardwareBuffer (see HandleImporter.h).
 *
 * AHardwareBuffer_createFromHandle imports through whichever gralloc mapper
 * the container runs (gralloc.gbm behind mapper 2.1, or minigbm's mapper 4)
 * and lets the mapper check the buffer against a description: minigbm wants
 * the exact width, height, format and stride. The HAL knows the first three
 * from the stream but not the stride, so the import tries the usual
 * alignments of the width; other mappers do not check and take the first.
 *
 * Waydroid's grallocs often have no YUV layout to give (waydroid issue #2339:
 * gralloc.gbm has no lock_ycbcr for flexible YUV, and minigbm's gbm_mesa
 * backend allocates YUV as an R8 blob and then fails to map it). When
 * lockPlanes gives no planes, the buffer is locked as plain memory and a
 * contiguous layout is laid over it: Android's YV12 rules for YV12, I420 for
 * YCBCR_420_888 (the layout the consumer then has to assume as well). The
 * dma-buf's size is checked first so a short buffer is refused rather than
 * overrun.
 */

#define LOG_TAG "ExtCamHandleImporter"

#include "HandleImporter.h"

#include <log/log.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vndk/hardware_buffer.h>

#include <cerrno>
#include <cstring>
#include <vector>

namespace android {
namespace hardware {
namespace camera {
namespace common {
namespace helper {

namespace {

// AHardwareBuffer_lock takes CPU usage bits only.
uint64_t cpuUsageOf(uint64_t usage) {
    const uint64_t cpu =
            usage & (AHARDWAREBUFFER_USAGE_CPU_READ_MASK | AHARDWAREBUFFER_USAGE_CPU_WRITE_MASK);
    return cpu != 0 ? cpu : AHARDWAREBUFFER_USAGE_CPU_WRITE_OFTEN;
}

uint32_t alignUp(uint32_t value, uint32_t alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

// The size of the buffer's memory: its first fd is the dma-buf in both
// gralloc.gbm's and minigbm's handles. 0 when unknown.
size_t dmabufBytes(buffer_handle_t handle) {
    if (handle == nullptr || handle->numFds < 1) {
        return 0;
    }
    const off_t end = lseek(handle->data[0], 0, SEEK_END);
    return end > 0 ? static_cast<size_t>(end) : 0;
}

bool mapped(void* address) {
    return address != nullptr && address != MAP_FAILED;
}

}  // namespace

bool HandleImporter::importBuffer(buffer_handle_t& handle) {
    if (handle == nullptr) {
        return false;
    }
    native_handle_t* clone = native_handle_clone(handle);
    if (clone == nullptr) {
        ALOGE("%s: cannot clone buffer handle %p: %s", __FUNCTION__, handle, strerror(errno));
        handle = nullptr;
        return false;
    }
    std::lock_guard<std::mutex> lock(mLock);
    mBuffers[clone] = nullptr;
    handle = clone;
    return true;
}

void HandleImporter::freeBuffer(buffer_handle_t handle) {
    if (handle == nullptr) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mLock);
        auto it = mBuffers.find(handle);
        if (it == mBuffers.end()) {
            ALOGE("%s: buffer %p was not imported", __FUNCTION__, handle);
            return;
        }
        if (it->second != nullptr) {
            AHardwareBuffer_release(it->second);
        }
        mBuffers.erase(it);
        mRefused.erase(handle);
        mNoPlanes.erase(handle);
    }
    native_handle_t* clone = const_cast<native_handle_t*>(handle);
    native_handle_close(clone);
    native_handle_delete(clone);
}

bool HandleImporter::importFence(const native_handle_t* handle, int& fd) const {
    if (handle == nullptr || handle->numFds == 0) {
        fd = -1;
    } else if (handle->numFds == 1) {
        fd = dup(handle->data[0]);
        if (fd < 0) {
            ALOGE("failed to dup fence fd %d", handle->data[0]);
            return false;
        }
    } else {
        ALOGE("invalid fence handle with %d file descriptors", handle->numFds);
        return false;
    }
    return true;
}

void HandleImporter::closeFence(int fd) const {
    if (fd >= 0) {
        close(fd);
    }
}

AHardwareBuffer* HandleImporter::bufferLocked(buffer_handle_t handle, uint32_t width,
                                              uint32_t height, uint32_t format, uint64_t usage) {
    auto it = mBuffers.find(handle);
    if (it == mBuffers.end()) {
        ALOGE("%s: buffer %p was not imported", __FUNCTION__, handle);
        return nullptr;
    }
    if (it->second != nullptr) {
        return it->second;
    }
    if (mRefused.count(handle) != 0) {
        return nullptr;  // logged at the first try
    }

    std::vector<uint32_t> strides;
    if (format == AHARDWAREBUFFER_FORMAT_BLOB) {
        strides = {0, width};  // minigbm only checks that a BLOB's stride is not too big
    } else {
        for (uint32_t alignment : {1u, 16u, 32u, 64u, 128u, 256u}) {
            const uint32_t stride = alignUp(width, alignment);
            if (strides.empty() || strides.back() != stride) {
                strides.push_back(stride);
            }
        }
    }

    AHardwareBuffer_Desc desc = {};
    desc.width = width;
    desc.height = height;
    desc.layers = 1;
    desc.format = format;
    desc.usage = usage;
    int err = 0;
    for (uint32_t stride : strides) {
        desc.stride = stride;
        AHardwareBuffer* buffer = nullptr;
        err = AHardwareBuffer_createFromHandle(&desc, handle,
                                               AHARDWAREBUFFER_CREATE_FROM_HANDLE_METHOD_CLONE,
                                               &buffer);
        if (err == 0 && buffer != nullptr) {
            ALOGV("%s: buffer %p is %ux%u format 0x%x stride %u", __FUNCTION__, handle, width,
                  height, format, stride);
            it->second = buffer;
            return buffer;
        }
    }
    ALOGE("%s: gralloc refused buffer %p as %ux%u format 0x%x: %d", __FUNCTION__, handle, width,
          height, format, err);
    mRefused.insert(handle);
    return nullptr;
}

void* HandleImporter::lock(buffer_handle_t& buf, uint64_t cpuUsage, size_t size) {
    std::lock_guard<std::mutex> lock(mLock);
    AHardwareBuffer* buffer = bufferLocked(buf, static_cast<uint32_t>(size), 1,
                                           AHARDWAREBUFFER_FORMAT_BLOB, cpuUsage);
    if (buffer == nullptr) {
        return nullptr;
    }
    const ARect rect = {0, 0, static_cast<int32_t>(size), 1};
    void* address = nullptr;
    const int err = AHardwareBuffer_lock(buffer, cpuUsageOf(cpuUsage), -1, &rect, &address);
    if (err != 0 || !mapped(address)) {
        ALOGE("%s: failed to lock %zu bytes: %d", __FUNCTION__, size, err);
        if (err == 0) {
            AHardwareBuffer_unlock(buffer, nullptr);
        }
        return nullptr;
    }
    return address;
}

android_ycbcr HandleImporter::lockYCbCr(buffer_handle_t& buf, uint64_t cpuUsage, int32_t format,
                                        uint32_t width, uint32_t height) {
    android_ycbcr layout = {};
    std::lock_guard<std::mutex> lock(mLock);
    AHardwareBuffer* buffer =
            bufferLocked(buf, width, height, static_cast<uint32_t>(format), cpuUsage);
    if (buffer == nullptr) {
        return layout;
    }
    const uint64_t usage = cpuUsageOf(cpuUsage);
    const ARect rect = {0, 0, static_cast<int32_t>(width), static_cast<int32_t>(height)};

    int err = 0;
    if (mNoPlanes.count(buf) == 0) {
        AHardwareBuffer_Planes planes = {};
        err = AHardwareBuffer_lockPlanes(buffer, usage, -1, &rect, &planes);
        if (err == 0 && planes.planeCount == 3 && planes.planes[0].data != nullptr &&
            planes.planes[1].data != nullptr && planes.planes[2].data != nullptr &&
            planes.planes[0].rowStride >= width && planes.planes[1].pixelStride > 0) {
            layout.y = planes.planes[0].data;
            layout.cb = planes.planes[1].data;
            layout.cr = planes.planes[2].data;
            layout.ystride = planes.planes[0].rowStride;
            layout.cstride = planes.planes[1].rowStride;
            layout.chroma_step = planes.planes[1].pixelStride;
            return layout;
        }
        // No usable layout, and there will be none for this buffer: it is
        // locked as plain memory from now on. gralloc.gbm's lock_ycbcr maps
        // the buffer before it finds it cannot describe the format and
        // returns still holding the lock, so let go of any lock first.
        AHardwareBuffer_unlock(buffer, nullptr);
        mNoPlanes.insert(buf);
    }

    void* base = nullptr;
    err = AHardwareBuffer_lock(buffer, usage, -1, &rect, &base);
    if (err != 0 || !mapped(base)) {
        ALOGE("%s: gralloc gave no YUV layout and no mapping for %ux%u format 0x%x: %d",
              __FUNCTION__, width, height, format, err);
        if (err == 0) {
            AHardwareBuffer_unlock(buffer, nullptr);
        }
        return layout;
    }

    uint8_t* y = static_cast<uint8_t*>(base);
    size_t ystride, cstride, bytes;
    if (format == HAL_PIXEL_FORMAT_YV12) {
        // Android's YV12: Y, then V, then U, strides aligned to 16.
        ystride = alignUp(width, 16);
        cstride = alignUp(ystride / 2, 16);
        layout.cr = y + ystride * height;
        layout.cb = static_cast<uint8_t*>(layout.cr) + cstride * height / 2;
    } else {
        ystride = width;
        cstride = width / 2;
        layout.cb = y + ystride * height;
        layout.cr = static_cast<uint8_t*>(layout.cb) + cstride * height / 2;
    }
    bytes = ystride * height + cstride * height;
    const size_t have = dmabufBytes(buf);
    if (have != 0 && have < bytes) {
        ALOGE("%s: buffer has %zu bytes, a %ux%u frame needs %zu", __FUNCTION__, have, width,
              height, bytes);
        AHardwareBuffer_unlock(buffer, nullptr);
        return android_ycbcr{};
    }
    ALOGW_IF(!mWarnedSynthetic, "%s: gralloc gave no YUV layout for format 0x%x; writing %s",
             __FUNCTION__, format, format == HAL_PIXEL_FORMAT_YV12 ? "YV12" : "contiguous I420");
    mWarnedSynthetic = true;
    layout.y = y;
    layout.ystride = ystride;
    layout.cstride = cstride;
    layout.chroma_step = 1;
    return layout;
}

void* HandleImporter::lockRgba(buffer_handle_t& buf, uint64_t cpuUsage, uint32_t width,
                               uint32_t height, uint32_t* strideBytes) {
    std::lock_guard<std::mutex> lock(mLock);
    AHardwareBuffer* buffer =
            bufferLocked(buf, width, height, AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM, cpuUsage);
    if (buffer == nullptr) {
        return nullptr;
    }
    const ARect rect = {0, 0, static_cast<int32_t>(width), static_cast<int32_t>(height)};
    AHardwareBuffer_Planes planes = {};
    const int err = AHardwareBuffer_lockPlanes(buffer, cpuUsageOf(cpuUsage), -1, &rect, &planes);
    if (err != 0 || planes.planeCount != 1 || !mapped(planes.planes[0].data) ||
        planes.planes[0].rowStride < width * 4) {
        ALOGE("%s: failed to lock %ux%u RGBA: %d", __FUNCTION__, width, height, err);
        if (err == 0) {
            AHardwareBuffer_unlock(buffer, nullptr);
        }
        return nullptr;
    }
    *strideBytes = planes.planes[0].rowStride;
    return planes.planes[0].data;
}

int HandleImporter::unlock(buffer_handle_t& buf) {
    std::lock_guard<std::mutex> lock(mLock);
    auto it = mBuffers.find(buf);
    if (it == mBuffers.end() || it->second == nullptr) {
        ALOGE("%s: buffer %p is not locked", __FUNCTION__, buf);
        return -1;
    }
    int32_t fence = -1;
    const int err = AHardwareBuffer_unlock(it->second, &fence);
    if (err != 0) {
        ALOGE("%s: failed to unlock buffer %p: %d", __FUNCTION__, buf, err);
        return -1;
    }
    return fence;
}

}  // namespace helper
}  // namespace common
}  // namespace camera
}  // namespace hardware
}  // namespace android
