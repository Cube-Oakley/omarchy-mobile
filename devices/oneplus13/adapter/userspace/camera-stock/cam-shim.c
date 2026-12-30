/* SPDX-License-Identifier: MIT
 * Compatibility layer for stock's camera stack in the OnePlus 13 camera lab
 * (scripts/camera-stock/cam-hal-lab.sh): the fingerprint lab's, plus the
 * property reads stock's camera libraries make straight through Bionic.
 * __system_property_get() and __system_property_read() find properties
 * inside Bionic, past the shim's __system_property_find(), so the lab's
 * file properties (its camera log masks among them) went unseen.
 *
 * Build like the fingerprint lab's shim (AArch64, -std=gnu11 -shared -fPIC
 * -nostdlib -mno-outline-atomics, linked against the runtime's Bionic
 * libc.so and libdl.so).
 */
#define FILE_PROPERTY_MAX	1024	/* stock's build properties are in the store */
#define SHIM_REGISTERED_IS_DECLARED	/* gralloc's allocator, on vndbinder here */
#define SHIM_LOG_MIN_PRIORITY	5	/* warnings up: CamX's verbose logs run to gigabytes */
#include "../fingerprint/fp-shim.c"

int __system_property_get(const char *name, char *value)
{
	static void *real;
	int (*get)(const char *, char *);

	if (name && property_get(name, value, NULL) > 0)
		return strlen(value);
	get = (int (*)(const char *, char *))real_function(&real, "__system_property_get");
	if (get)
		return get(name, value);
	value[0] = 0;
	return 0;
}

int __system_property_read(const void *pi, char *name, char *value)
{
	static void *real;
	int (*read)(const void *, char *, char *);

	if (is_file_property(pi)) {
		const char *key = ((const struct file_property *)pi)->name;

		if (name) {	/* the deprecated call's buffer: PROP_NAME_MAX (32) */
			strncpy(name, key, 31);
			name[31] = 0;
		}
		return property_get(key, value, "");
	}
	read = (int (*)(const void *, char *, char *))real_function(&real, "__system_property_read");
	return read ? read(pi, name, value) : -1;
}

/* OPLUS's release builds overwrite CamX's log masks after reading
 * camxoverridesettings.txt (SettingsManager::OverrideLogSettingsAtConfigureFile,
 * and OverrideUpdateLogSettings with its "confidential log" decision from
 * ro.build.release_type and ro.version.confidential; both called through
 * the PLT): the lab keeps the masks its settings file sets. */
void _ZN4CamX15SettingsManager34OverrideLogSettingsAtConfigureFileEv(void *self)
{
	(void)self;
}

void _ZN4CamX15SettingsManager25OverrideUpdateLogSettingsEv(void *self)
{
	(void)self;
}

/* OPLUS's camera layer (camera.oemlayer.so) polls its sensor looper
 * (libsensorbridge's OemLayer::OLooper) for shake data even when, as here,
 * there is no sensor service and so no looper behind it: the real poll waits
 * on a condition variable that was never set up. Without a sensor service a
 * poll can only time out, so it sleeps out its timeout (a second for an
 * unbounded one) and says so; a wake has nothing to wake. */
#include <time.h>
#define ALOOPER_POLL_TIMEOUT	-3

int _ZN8OemLayer7OLooper8pollOnceEiPiS1_PPv(void *self, int timeout_ms, int *fd, int *events,
					    void **data)
{
	struct timespec wait = { 1, 0 };

	(void)self;
	if (timeout_ms >= 0) {
		wait.tv_sec = timeout_ms / 1000;
		wait.tv_nsec = (long)(timeout_ms % 1000) * 1000000;
	}
	nanosleep(&wait, NULL);
	if (fd)
		*fd = 0;
	if (events)
		*events = 0;
	if (data)
		*data = NULL;
	return ALOOPER_POLL_TIMEOUT;
}

void _ZN8OemLayer7OLooper4wakeEv(void *self)
{
	(void)self;
}
