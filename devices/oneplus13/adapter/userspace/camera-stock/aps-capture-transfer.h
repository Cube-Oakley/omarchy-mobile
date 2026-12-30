// SPDX-License-Identifier: MIT
// Private same-device protocol; image data travels through HardwareBuffer handles.
#pragma once
#include <stdint.h>
struct ApsCaptureRequest {
    uint32_t version, frame, exposure, reserved;
    int64_t timestamp;
};
struct ApsCaptureReply {
    uint64_t buffer_id;
    uint32_t width, height, format, reserved;
};
