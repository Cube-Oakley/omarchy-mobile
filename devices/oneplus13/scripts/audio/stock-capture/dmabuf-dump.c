// dmabuf-dump PID OUTDIR: copy every dma-buf the process holds (pidfd_getfd),
// map it read-only and write it to OUTDIR/<inode>-<size>.bin. Read-only.
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	char path[256], link[256];
	struct dirent *de;
	DIR *dir;
	int pidfd;

	if (argc != 3)
		return 2;
	pidfd = syscall(SYS_pidfd_open, atoi(argv[1]), 0);
	if (pidfd < 0) { perror("pidfd_open"); return 1; }
	snprintf(path, sizeof(path), "/proc/%s/fd", argv[1]);
	dir = opendir(path);
	if (!dir) { perror("opendir"); return 1; }
	while ((de = readdir(dir))) {
		struct stat st;
		ssize_t n;
		void *map;
		int fd, out;
		off_t size;

		snprintf(path, sizeof(path), "/proc/%s/fd/%s", argv[1], de->d_name);
		n = readlink(path, link, sizeof(link) - 1);
		if (n <= 0)
			continue;
		link[n] = 0;
		if (!strstr(link, "dmabuf"))
			continue;
		fd = syscall(SYS_pidfd_getfd, pidfd, atoi(de->d_name), 0);
		if (fd < 0) { perror("pidfd_getfd"); continue; }
		fstat(fd, &st);
		size = lseek(fd, 0, SEEK_END);
		map = mmap(NULL, size, PROT_READ, MAP_SHARED, fd, 0);
		if (map == MAP_FAILED) { fprintf(stderr, "fd %s ino %lu size %ld: mmap failed\n", de->d_name, (unsigned long)st.st_ino, (long)size); close(fd); continue; }
		snprintf(path, sizeof(path), "%s/%lu-%ld.bin", argv[2], (unsigned long)st.st_ino, (long)size);
		out = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (out >= 0) { write(out, map, size); close(out); }
		printf("fd %s ino %lu size %ld -> %s\n", de->d_name, (unsigned long)st.st_ino, (long)size, path);
		munmap(map, size);
		close(fd);
	}
	return 0;
}
