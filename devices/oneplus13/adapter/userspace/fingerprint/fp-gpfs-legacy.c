/* SPDX-License-Identifier: BSD-3-Clause
 * Legacy GPFS commands 0..3 for Goodix's stock trusted app. Compile into
 * minkipc libgpfsservice and call before its newer relative-path dispatcher.
 * Wire layout agrees with gpfs_msg.h; legacy paths are absolute. Confine
 * access to three fingerprint directories under the explicit lab root.
 * Payloads are opaque, encrypted by QTEE; never log their contents.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NAME_SIZE 256
#define CHUNK_MAX (500U * 1024)
#define FILE_MAX (16U * 1024 * 1024)

static uint32_t word(const void *p)
{
	uint32_t n;
	memcpy(&n, p, sizeof(n));
	return n;
}

/* Resolve every directory without following symlinks, even in a lab root
 * writable by the HAL. The final component is opened with O_NOFOLLOW too. */
static int parent(const char path[NAME_SIZE], char name[NAME_SIZE], int writing)
{
	static const char *const bases[] = {
		"/data/vendor_de/0/fpdata/", "/data/vendor/persist/data/",
		"/mnt/vendor/persist/data/",
	};
	const char *root = getenv("FP_GPFS_ROOT"), *base = NULL;
	char dirs[NAME_SIZE], *save, *component;
	int fd;
	if (!root || root[0] != '/' || !memchr(path, 0, NAME_SIZE)) {
		errno = EINVAL; return -1;
	}
	for (unsigned i = 0; i < sizeof(bases) / sizeof(bases[0]); i++)
		if (!strncmp(path, bases[i], strlen(bases[i]))) {
			if (i == 2 && writing) { errno = EROFS; return -1; }
			base = bases[i]; break;
		}
	if (!base) { errno = EACCES; return -1; }
	const char *leaf = path + strlen(base);
	if (!*leaf || strchr(leaf, '/') || !strcmp(leaf, ".") || !strcmp(leaf, "..")) {
		errno = EACCES; return -1;
	}
	strcpy(name, leaf);
	strcpy(dirs, base + 1);
	fd = open(root, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0) return -1;
	for (component = strtok_r(dirs, "/", &save); component;
	     component = strtok_r(NULL, "/", &save)) {
		int next = openat(fd, component, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		int error = errno;
		close(fd);
		if (next < 0) { errno = error; return -1; }
		fd = next;
	}
	return fd;
}

static int regular(int fd)
{
	struct stat st;
	if (fstat(fd, &st)) return errno;
	return S_ISREG(st.st_mode) && st.st_size <= FILE_MAX ? 0 : EINVAL;
}

static int backup(int dir, const char *name, int fd)
{
	char dest[NAME_SIZE + 4], tmp[NAME_SIZE + 16], buf[16384];
	off_t offset = 0;
	int err = 0;
	snprintf(dest, sizeof(dest), "%s.bak", name);
	snprintf(tmp, sizeof(tmp), "%s.bak.new", name);
	int out = openat(dir, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (out < 0) return errno;
	for (;;) {
		ssize_t n = pread(fd, buf, sizeof(buf), offset);
		if (n < 0) { if (errno == EINTR) continue; err = errno; break; }
		if (!n) break;
		for (ssize_t done = 0; done < n;) {
			ssize_t w = write(out, buf + done, n - done);
			if (w < 0 && errno == EINTR) continue;
			if (w <= 0) { err = w ? errno : EIO; break; }
			done += w;
		}
		if (err) break;
		offset += n;
		if (offset > FILE_MAX) { err = EFBIG; break; }
	}
	if (!err && fsync(out)) err = errno;
	if (close(out) && !err) err = errno;
	if (!err && renameat(dir, tmp, dir, dest)) err = errno;
	if (err) unlinkat(dir, tmp, 0);
	return err;
}

/* Shared request/response buffer, little-endian host. -1 means malformed
 * transport; otherwise errno at byte 4 and byte count at byte 8 for R/W. */
int fp_gpfs_legacy(void *buffer, size_t length)
{
	unsigned char *b = buffer;
	char path[NAME_SIZE], name[NAME_SIZE], target[NAME_SIZE];
	int dir = -1, fd = -1, to = -1, err = EINVAL;
	uint32_t done = 0, cmd, offset = 0, count = 0, saved = 0;
	if (!b || length < 4) return -1;
	cmd = word(b);
	if (cmd > 3 || length < (cmd == 3 ? 516U : cmd == 1 ? 272U : cmd == 0 ? 268U : 260U))
		return -1;
	memcpy(path, b + 4, NAME_SIZE);
	if (cmd <= 1) {
		offset = word(b + 260); count = word(b + 264);
		if (cmd == 1) saved = word(b + 268);
		/* Stock accepts the remaining file size here, returns at most one
		 * 500 KiB chunk, and the TA advances by the returned byte count. */
		if (count > FILE_MAX) goto out;
		if (count > CHUNK_MAX) count = CHUNK_MAX;
		if (count > length - (cmd == 1 ? 272U : 12U) ||
		    offset > FILE_MAX || count > FILE_MAX - offset) goto out;
	}
	dir = parent(path, name, cmd != 0);
	if (dir < 0) { err = errno; goto out; }
	if (cmd == 2) {
		err = unlinkat(dir, name, 0) ? errno : 0;
	} else if (cmd == 3) {
		memcpy(path, b + 260, NAME_SIZE);
		to = parent(path, target, 1);
		err = to < 0 ? errno : renameat(dir, name, to, target) ? errno : 0;
		if (!err && fsync(to)) err = errno;
	} else {
		fd = openat(dir, name, (cmd ? O_RDWR | O_CREAT : O_RDONLY) | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
		if (fd < 0) { err = errno; goto out; }
		err = regular(fd);
		if (err) goto out;
		if (cmd && saved && (err = backup(dir, name, fd))) goto out;
		while (done < count) {
			ssize_t n = cmd ? pwrite(fd, b + 272 + done, count - done, offset + done) :
				pread(fd, b + 12 + done, count - done, offset + done);
			if (n < 0) { if (errno == EINTR) continue; err = errno; break; }
			if (!n) { if (cmd) err = EIO; break; }
			done += n;
		}
		if (cmd && !err && fsync(fd)) err = errno;
	}
	if (cmd && !err && fsync(dir)) err = errno;
out:
	if (fd >= 0 && close(fd) && !err) err = errno;
	if (dir >= 0) close(dir);
	if (to >= 0) close(to);
	memcpy(b + 4, &err, 4);
	if (cmd <= 1) { if (err) done = 0; memcpy(b + 8, &done, 4); }
	fprintf(stderr, "gpfs legacy: cmd=%u bytes=%u error=%d\n", cmd, done, err);
	return 0;
}
