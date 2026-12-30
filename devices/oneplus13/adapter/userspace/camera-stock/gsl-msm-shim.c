/* SPDX-License-Identifier: MIT
 * Stock GSL on mainline msm, for the camera provider's own GPU work (SAT's
 * fusion of two cameras' frames runs on OpenCL in the provider): the two
 * functional parts of aps-gsl-drm-probe.c, which the APS worker preloads,
 * without its per-call tracing.
 * - Allocations: GSL's legacy MSM backend has no translation for write-back
 *   memory (with or without IO-coherence) and fails them; they take its
 *   write-combined path, which it supports.
 * - Device info: its ioctl_drm_device_getinfo_ext knows three Adreno 6xx
 *   chips and leaves the A830's UBWC mode NONE, the highest bank bit unset and
 *   the minimum access length at 64, so it tiles every CPU upload for the
 *   4-channel macrotile while the GPU runs 8-channel (RBBM_NC_MODE_CNTL 1):
 *   half of each uploaded texture or image lands in the wrong place. KGSL's
 *   values for this phone instead (qcom,ubwc-mode 5 = GSL's 7; gen8_0_1: bank
 *   bit 16, access length 32, UCHE GMEM at ALIGN(12 MiB, 64 MiB)).
 * Each hook replaces one slot of GSL's DRM ioctl table, found by its current
 * value; a table not as expected is left alone. GSL_MSM_SHIM=0 disables it.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define TABLE_SLOTS (592 / sizeof(void *))

static int (*allocate_original)(unsigned, uint64_t, uint64_t, void *);
static int (*getinfo_original)(unsigned, void *);
static int (*getproperty_original)(unsigned, unsigned, void *, unsigned);

static int allocate_wc(unsigned device, uint64_t flags, uint64_t size, void *descriptor)
{
	if ((flags & UINT64_C(0x0c000000)) == UINT64_C(0x0c000000))
		flags &= ~UINT64_C(0x8c000000);
	return allocate_original(device, flags, size, descriptor);
}

/* Device info fields (valid bits in +0x20): +0x28 UCHE GMEM address (0x1),
 * +0x44 highest bank bit (0x8), +0x48 UBWC mode (0x10), +0x4c minimum
 * access length (0x20); +0x4 the chip ID. */
static int get_info(unsigned device, void *info)
{
	const int rc = getinfo_original(device, info);
	uint8_t *i = info;
	if (rc || !i || *(uint32_t *)(i + 4) != 0x44050001 || (*(uint64_t *)(i + 0x20) & 0x10))
		return rc;
	*(uint64_t *)(i + 0x28) = UINT64_C(0x4000000);
	*(uint32_t *)(i + 0x44) = 16;
	*(uint32_t *)(i + 0x48) = 7;
	*(uint32_t *)(i + 0x4c) = 32;
	*(uint64_t *)(i + 0x20) |= 0x1 | 0x8 | 0x10 | 0x20;
	return rc;
}

/* The same values as properties (UBWC mode, bank bit, access length, UCHE
 * GMEM), which the backend answers with -6. */
static int get_property(unsigned device, unsigned type, void *value, unsigned size)
{
	const int rc = getproperty_original(device, type, value, size);
	if (!rc || !value) return rc;
	if (size == 4 && (type == 0x1B || type == 0x17 || type == 0x1A)) {
		*(uint32_t *)value = type == 0x1B ? 5 : type == 0x17 ? 16 : 32;
		return 0;
	}
	if (size == 8 && type == 0x13) {
		*(uint64_t *)value = UINT64_C(0x4000000);
		return 0;
	}
	return rc;
}

/* The one slot of GSL's DRM ioctl table that holds ORIGINAL, or none. */
static void **slot_of(void **table, void *original)
{
	void **slot = NULL;
	unsigned matches = 0;
	for (unsigned i = 0; original && i < TABLE_SLOTS; i++)
		if (table[i] == original) { slot = &table[i]; matches++; }
	return matches == 1 ? slot : NULL;
}

static int write_slot(void **slot, void *replacement)
{
	const long pagesize = sysconf(_SC_PAGESIZE);
	if (pagesize <= 0) return -1;
	void *page = (void *)((uintptr_t)slot & ~((uintptr_t)pagesize - 1));
	if (mprotect(page, (size_t)pagesize, PROT_READ | PROT_WRITE)) return -1;
	*slot = replacement;
	return mprotect(page, (size_t)pagesize, PROT_READ);
}

__attribute__((constructor)) static void initialize(void)
{
	const char *mode = getenv("GSL_MSM_SHIM");
	if (mode && !strcmp(mode, "0")) return;
	void *gsl = dlopen("libgsl.so", RTLD_NOW | RTLD_LOCAL);
	if (!gsl) return;	/* a process without the GPU */
	void **table = dlsym(gsl, "gsl_drm_ioctl_ops");
	allocate_original = dlsym(gsl, "ioctl_drm_sharedmem_alloc");
	getinfo_original = dlsym(gsl, "ioctl_drm_device_getinfo_ext");
	getproperty_original = dlsym(gsl, "ioctl_drm_device_getproperty");
	void **allocate = table ? slot_of(table, (void *)allocate_original) : NULL;
	void **info = table ? slot_of(table, (void *)getinfo_original) : NULL;
	void **property = table ? slot_of(table, (void *)getproperty_original) : NULL;
	if (!allocate || !info || !property || write_slot(allocate, (void *)allocate_wc) ||
	    write_slot(info, (void *)get_info) || write_slot(property, (void *)get_property)) {
		fprintf(stderr, "gsl-msm-shim: GSL's DRM table not as expected; left alone\n");
		return;
	}
	fprintf(stderr, "gsl-msm-shim: write-back allocations as WC; A830 device info as KGSL's\n");
}
