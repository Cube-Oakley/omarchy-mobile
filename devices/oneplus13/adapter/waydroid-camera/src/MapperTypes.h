// SPDX-License-Identifier: Apache-2.0
/*
 * The two plain types AOSP's external camera HAL takes from the HIDL gralloc
 * mapper (android/hardware/graphics/mapper/2.0/IMapper.h), with the same
 * names and layout. The HAL only uses them for its own CPU-side frames and
 * crop rectangles; gralloc itself is reached through AHardwareBuffer here
 * (HandleImporter.cpp), so the HIDL mapper and libhidlbase stay out of the
 * build.
 */
#pragma once

#include <cstdint>

namespace android::hardware::graphics::mapper::V2_0 {

struct YCbCrLayout {
    void* y;
    void* cb;
    void* cr;
    uint32_t yStride;
    uint32_t cStride;
    uint32_t chromaStep;
};

struct IMapper {
    struct Rect {
        int32_t left;
        int32_t top;
        int32_t width;
        int32_t height;
    };
};

}  // namespace android::hardware::graphics::mapper::V2_0
