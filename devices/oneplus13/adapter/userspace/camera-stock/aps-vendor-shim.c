// SPDX-License-Identifier: MIT
// Diagnostic allocator alias on the existing vendor Binder bus. The normal
// camera provider and its allocator keep their original service registration.
#define AServiceManager_getService aps_default_getService
#define AServiceManager_waitForService aps_default_waitForService
#define AServiceManager_checkService aps_default_checkService
#define AServiceManager_isDeclared aps_default_isDeclared
#include "cam-shim.c"
#undef AServiceManager_getService
#undef AServiceManager_waitForService
#undef AServiceManager_checkService
#undef AServiceManager_isDeclared

static const char *allocator_instance(const char *name)
{
    const char *enabled = getenv("APS_GPU_ALLOCATOR");
    if (enabled && !strcmp(enabled, "1") && name &&
        !strcmp(name, "android.hardware.graphics.allocator.IAllocator/default"))
        return "android.hardware.graphics.allocator.IAllocator/omarchy_drm_probe";
    return name;
}

void *AServiceManager_getService(const char *name)
{ return aps_default_getService(allocator_instance(name)); }
void *AServiceManager_waitForService(const char *name)
{ return aps_default_waitForService(allocator_instance(name)); }
void *AServiceManager_checkService(const char *name)
{ return aps_default_checkService(allocator_instance(name)); }
bool AServiceManager_isDeclared(const char *name)
{ return aps_default_isDeclared(allocator_instance(name)); }

int AServiceManager_addServiceWithFlags(void *binder, const char *name, unsigned flags)
{
    int (*real)(void *, const char *, unsigned) = dlsym(RTLD_NEXT, "AServiceManager_addServiceWithFlags");
    const char *target = allocator_instance(name);
    if (!real) return -38;
    if (target != name) fprintf(stderr, "APS allocator diagnostic: registering %s\n", target);
    return real(binder, target, flags);
}
