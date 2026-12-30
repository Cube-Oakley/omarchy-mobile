/* SPDX-License-Identifier: Apache-2.0
 * Copyright (C) 2009 The Android Open Source Project
 * Minimal native_handle_t declaration from libcutils/include/cutils/native_handle.h.
 * The VNDK C import API is declared in frameworks/native/libs/nativewindow/
 * include/vndk/hardware_buffer.h. No GraphicBuffer C++ layout is used.
 */
#pragma once
#include <android/hardware_buffer.h>
typedef struct native_handle {
    int version;
    int numFds;
    int numInts;
    int data[0];
} native_handle_t;
using ApsImportBuffer = int (*)(const AHardwareBuffer_Desc *, const native_handle_t *,
                              int32_t, AHardwareBuffer **);
constexpr int kCloneNativeHandle = 3;
