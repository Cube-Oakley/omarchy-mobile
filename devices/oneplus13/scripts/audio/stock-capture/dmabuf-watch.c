// dmabuf-watch PID INODE OUTDIR SECONDS: map one dma-buf of the process
// (pidfd_getfd, read-only) and save every distinct content as
// OUTDIR/<realtime-ns>.bin, polling as fast as possible.
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

static long long now(clockid_t c) { struct timespec t; clock_gettime(c, &t); return t.tv_sec * 1000000000LL + t.tv_nsec; }

int main(int argc, char **argv)
{
	char path[256], link[256];
	struct dirent *de;
	unsigned long want = strtoul(argv[2], NULL, 0);
	int pidfd = syscall(SYS_pidfd_open, atoi(argv[1]), 0), fd = -1;
	DIR *dir;

	snprintf(path, sizeof(path), "/proc/%s/fd", argv[1]);
	dir = opendir(path);
	while (dir && (de = readdir(dir))) {
		struct stat st;
		int f;
		snprintf(path, sizeof(path), "/proc/%s/fd/%s", argv[1], de->d_name);
		if (readlink(path, link, sizeof(link) - 1) <= 0 || stat(path, &st) || st.st_ino != want)
			continue;
		f = syscall(SYS_pidfd_getfd, pidfd, atoi(de->d_name), 0);
		if (f >= 0) { fd = f; break; }
	}
	if (fd < 0) { fprintf(stderr, "dma-buf %lu not found\n", want); return 1; }
	off_t size = lseek(fd, 0, SEEK_END);
	const char *map = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
	char *last = calloc(1, size), *cur = malloc(size);
	long long end = now(CLOCK_MONOTONIC) + atoll(argv[4]) * 1000000000LL;
	int n = 0;
	while (now(CLOCK_MONOTONIC) < end) {
		memcpy(cur, map, size);
		if (memcmp(cur, last, size)) {
			snprintf(path, sizeof(path), "%s/%lld.bin", argv[3], now(CLOCK_REALTIME));
			int out = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
			write(out, cur, size); close(out);
			memcpy(last, cur, size);
			n++;
		}
	}
	printf("%d snapshots\n", n);
	return 0;
}
