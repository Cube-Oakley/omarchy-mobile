/* SPDX-License-Identifier: MIT
 * Compatibility layer for stock's fingerprint stack in the OnePlus 13
 * fingerprint lab: the Pixel lab's (file-backed properties in /properties,
 * logging to stderr, SELinux answered, Binder's context manager without
 * security contexts, the power HAL and sensor service absent), with
 * OPLUS's own services and the stats service absent too. The HAL looks
 * them up for boosts, statistics, touch modes and reports, and carries on
 * without them; a lookup that would wait fails at once instead.
 *
 * Build like the Pixel's (AArch64, -std=gnu11 -shared -fPIC -nostdlib
 * -mno-outline-atomics, linked against the runtime's Bionic libc.so and
 * libdl.so).
 */
#ifndef OP13_SHIM_EXTRA_ABSENT	/* more, from a lab that includes this one */
#define OP13_SHIM_EXTRA_ABSENT
#endif
#define FP_SHIM_EXTRA_ABSENT \
	"vendor.oplus.hardware.osense.", "vendor.oplus.hardware.performance.", \
	"vendor.oplus.hardware.commondcs.", \
	"vendor.oplus.hardware.olc2.", "vendor.oplus.hardware.urcc.", \
	"android.frameworks.stats.", OP13_SHIM_EXTRA_ABSENT
#include "../../../../pixel7pro/fingerprint/fp-shim.c"

/* Android 16 servicemanager no longer falls back to getpidcon for a remote
 * Binder call without a SID: Access.cpp aborts instead. The inherited shim
 * disables Binder security-context requests because this lab kernel has no
 * SELinux. Supply the same synthetic context as its getpidcon compatibility
 * path. This is ONLY for the capability-free, private-binderfs lab; it is
 * not an authorization check and must not be used on Android's system bus.
 * Preserve an actual Binder SID whenever one is available.
 */
const char *_ZNK7android14IPCThreadState13getCallingSidEv(void *self)
{
	static void *real;
	const char *(*get_sid)(void *) = (const char *(*)(void *))
		real_function(&real, "_ZNK7android14IPCThreadState13getCallingSidEv");
	const char *sid = get_sid ? get_sid(self) : NULL;

	return sid ? sid : "u:r:fingerprint_lab:s0";
}

/* Stock's system libbinder_ndk with the vendor libbinder: in one linker
 * namespace (no linker configuration here) the HAL gets the vendor copy,
 * which lacks a few system-only functions libbinder_ndk links against.
 * Binder tracing is off; the RPC accessor and passthrough functions are
 * never used by these programs and abort if they ever are. */
uint64_t _ZN7android6binder2os22get_trace_enabled_tagsEv(void)
{
	return 0;
}

static void __attribute__((noreturn)) not_here(const char *function)
{
	log_text("%s is not available in this lab", function);
	abort();
}

#define NOT_HERE(mangled, name) \
	void mangled(void) { not_here(name); }
NOT_HERE(_ZN7android14createAccessorERKNS_8String16EONSt3__18functionIFiS2_P8sockaddrjEEE,
	 "android::createAccessor")
NOT_HERE(_ZN7android16delegateAccessorERKNS_8String16ERKNS_2spINS_7IBinderEEEPS5_,
	 "android::delegateAccessor")
NOT_HERE(_ZN7android16validateAccessorERKNS_8String16ERKNS_2spINS_7IBinderEEE,
	 "android::validateAccessor")
NOT_HERE(_ZN7android19addAccessorProviderEONSt3__13setINS0_12basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEENS0_4lessIS7_EENS5_IS7_EEEEONS0_8functionIFNS_2spINS_7IBinderEEERKNS_8String16EEEE,
	 "android::addAccessorProvider")
NOT_HERE(_ZN7android22removeAccessorProviderENSt3__18weak_ptrINS_16AccessorProviderEEE,
	 "android::removeAccessorProvider")
NOT_HERE(_ZN7android26openDeclaredPassthroughHalERKNS_8String16ES2_i,
	 "android::openDeclaredPassthroughHal")

/* hwservicemanager's SELinux handle, answered like servicemanager's */
void *selinux_android_hw_service_context_handle(void)
{
	return selinux_android_service_context_handle();
}

/* Properties set through libc (libbase's SetProperty(): the service
 * managers' ready flags) go to the file store too; there is no property
 * service here. */
int __system_property_set(const char *key, const char *value)
{
	return property_set(key, value);
}
