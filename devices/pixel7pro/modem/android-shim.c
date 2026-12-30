/* SPDX-License-Identifier: MIT
 * Small compatibility layer for this phone's unmodified cbd/rfsd binaries.
 * Properties are ordinary files within the RAM-only chroot. Log values that
 * might contain subscriber/device identity are removed before reaching stderr.
 * Build with the AArch64 compiler, -shared -fPIC -nostdlib: Bionic resolves
 * these libc calls at runtime; do not link against the host's glibc.
 */
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int property_path(char *path, size_t size, const char *key)
{
	if (!key || !*key || strlen(key) > 96)
		return -1;
	for (const char *p = key; *p; ++p)
		if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
		      (*p >= '0' && *p <= '9') || *p == '_' || *p == '.' || *p == '-'))
			return -1;
	return snprintf(path, size, "/properties/%s", key) >= (int)size ? -1 : 0;
}

int property_get(const char *key, char *value, const char *fallback)
{
	char path[128];
	ssize_t n = -1;
	int fd;

	if (!property_path(path, sizeof(path), key)) {
		fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd >= 0) {
			n = read(fd, value, 91);
			close(fd);
		}
	}
	if (n < 0)
		n = snprintf(value, 92, "%s", fallback ? fallback : "");
	if (n > 91)
		n = 91;
	value[n] = 0;
	return n;
}

int property_set(const char *key, const char *value)
{
	char path[128], temporary[160];
	int fd, result;
	size_t n;

	if (property_path(path, sizeof(path), key) || !value || (n = strlen(value)) > 91)
		return -1;
	snprintf(temporary, sizeof(temporary), "%s.%d.tmp", path, getpid());
	fd = open(temporary, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0)
		return -1;
	/* Readable by every user whatever the umask, as Android's properties
	 * are: a lab's services run as different users. */
	result = fchmod(fd, 0644) == 0 && write(fd, value, n) == (ssize_t)n ? 0 : -1;
	close(fd);
	if (!result)
		result = rename(temporary, path);
	if (result)
		unlink(temporary);
	return result;
}

int32_t property_get_int32(const char *key, int32_t fallback)
{
	char value[92], *end;
	long number;
	if (!property_get(key, value, ""))
		return fallback;
	number = strtol(value, &end, 0);
	return *end || number < INT32_MIN || number > INT32_MAX ? fallback : number;
}

bool property_get_bool(const char *key, bool fallback)
{
	char value[92];
	if (!property_get(key, value, ""))
		return fallback;
	if (!strcmp(value, "1") || !strcmp(value, "true") || !strcmp(value, "y") ||
	    !strcmp(value, "yes") || !strcmp(value, "on"))
		return true;
	if (!strcmp(value, "0") || !strcmp(value, "false") || !strcmp(value, "n") ||
	    !strcmp(value, "no") || !strcmp(value, "off"))
		return false;
	return fallback;
}

/* The lowest log priority printed (Android's: 2 verbose ... 6 error):
 * OMARCHY_LOG_PRIORITY if set, else SHIM_LOG_MIN_PRIORITY (everything unless
 * the including shim says otherwise). */
#ifndef SHIM_LOG_MIN_PRIORITY
#define SHIM_LOG_MIN_PRIORITY	0
#endif
extern char *getenv(const char *name);

static int log_wanted(int priority)
{
	static int floor = -1;
	if (floor < 0) {
		const char *value = getenv("OMARCHY_LOG_PRIORITY");
		floor = value && *value >= '0' && *value <= '9' ? *value - '0' : SHIM_LOG_MIN_PRIORITY;
	}
	return priority >= floor;
}

/* Chatty code (a poll loop failing every second, CamX's warnings on every
 * frame) would fill a lab's log, which lives in RAM: a line seen LOG_REPEATS
 * times is printed again only every thousandth time, with its count. Lines
 * that differ only in their numbers (frame numbers, times) count as one.
 * They are told apart by a hash, kept in one of two slots it picks; a
 * collision only prints more. */
#define LOG_REPEATS	5
#define LOG_SLOTS	512
static struct {
	uint64_t hash;
	uint32_t count;
} log_seen[LOG_SLOTS];
static char log_seen_lock;

static uint32_t log_count(const char *line, size_t len)
{
	uint64_t hash = 1469598103934665603ull;	/* FNV-1a */
	uint32_t count;
	for (size_t i = 0; i < len; i++) {
		unsigned char c = line[i];
		if (c >= '0' && c <= '9') {	/* a run of digits: one '#' */
			while (i + 1 < len && line[i + 1] >= '0' && line[i + 1] <= '9')
				i++;
			c = '#';
		}
		hash = (hash ^ c) * 1099511628211ull;
	}
	unsigned a = hash % LOG_SLOTS, b = (hash >> 32) % LOG_SLOTS;
	while (__atomic_test_and_set(&log_seen_lock, __ATOMIC_ACQUIRE))
		;	/* threads log at once */
	unsigned slot = log_seen[a].hash == hash ? a
		      : log_seen[b].hash == hash ? b
		      : log_seen[a].count <= log_seen[b].count ? a : b;
	if (log_seen[slot].hash != hash) {
		log_seen[slot].hash = hash;
		log_seen[slot].count = 0;
	}
	count = ++log_seen[slot].count;
	__atomic_clear(&log_seen_lock, __ATOMIC_RELEASE);
	return count;
}

static int log_message(const char *format, va_list args)
{
	char line[2048], lower[2048];
	size_t len;
	uint32_t seen;
	vsnprintf(line, sizeof(line), format, args);
	len = strlen(line);
	while (len && line[len - 1] == '\n')	/* one line each */
		line[--len] = 0;
	seen = log_count(line, len);
	if (seen > LOG_REPEATS && seen % 1000)
		return 0;
	for (size_t i = 0; i <= len; i++)
		lower[i] = line[i] >= 'A' && line[i] <= 'Z' ? line[i] + 32 : line[i];
	if (strstr(lower, "imei") || strstr(lower, "imsi") || strstr(lower, "iccid") ||
	    strstr(lower, "cpid") || strstr(lower, "cpsha") || strstr(lower, "cpsig") ||
	    strstr(lower, "serial") || strstr(lower, "chosen/config"))
		return 0;
	/* Also suppress unlabeled long decimal identifiers. */
	for (size_t i = 0, digits = 0; i < len; i++) {
		digits = line[i] >= '0' && line[i] <= '9' ? digits + 1 : 0;
		if (digits >= 14)
			return 0;
	}
	write(STDERR_FILENO, line, len);
	if (seen >= LOG_REPEATS) {
		char note[64];
		int n = snprintf(note, sizeof(note), seen == LOG_REPEATS
				 ? " (seen %u times; from now on every 1000th)" : " (seen %u times)",
				 (unsigned)seen);
		write(STDERR_FILENO, note, n);
	}
	write(STDERR_FILENO, "\n", 1);
	return 0;
}

int __android_log_print(int priority, const char *tag, const char *format, ...)
{
	va_list args;
	int result;
	if (!log_wanted(priority))
		return 0;
	va_start(args, format);
	result = log_message(format, args);
	va_end(args);
	return result;
}

int __android_log_buf_print(int buffer, int priority, const char *tag, const char *format, ...)
{
	va_list args;
	int result;
	if (!log_wanted(priority))
		return 0;
	va_start(args, format);
	result = log_message(format, args);
	va_end(args);
	return result;
}
