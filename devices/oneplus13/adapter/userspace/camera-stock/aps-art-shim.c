// SPDX-License-Identifier: MIT
// ART and APS have separate libbinder instances. A process-wide Binder lookup
// wrapper would forward APS calls into ART's system bus via RTLD_NEXT.
// Keep the existing property/logging compatibility, but leave Binder lookups
// to each namespace. APS gets its own full shim with libbinder_ndk in its group.
#define AServiceManager_getService omarchy_art_unused_getService
#define AServiceManager_waitForService omarchy_art_unused_waitForService
#define AServiceManager_checkService omarchy_art_unused_checkService
#define AServiceManager_isDeclared omarchy_art_unused_isDeclared
#include "cam-shim.c"
