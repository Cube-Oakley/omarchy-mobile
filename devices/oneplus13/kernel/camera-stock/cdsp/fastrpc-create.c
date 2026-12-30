// SPDX-License-Identifier: MIT
/* Create the original unsigned shell through the upstream ABI, then get its
 * actual ASID using adsp_current_process method 5. No model/library loading.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include "fastrpc.h"
#ifdef FASTRPC_IOCTL_MULTIMODE_INVOKE
#include "fastrpc-signals.h"
#endif

static int heap_probe(int rpc, int heap, uint64_t bytes)
{
	struct dma_heap_allocation_data alloc = {
		.len = bytes, .fd_flags = O_RDWR | O_CLOEXEC,
	};
	int result = 1;
	if (ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &alloc)) { perror("heap allocate"); return 1; }
	void *data = mmap(NULL, alloc.len, PROT_READ | PROT_WRITE, MAP_SHARED, alloc.fd, 0);
	if (data == MAP_FAILED) { perror("heap mmap"); close(alloc.fd); return 1; }
	struct fastrpc_req_mmap map = {
		.fd = alloc.fd, .flags = 0x1000, .vaddrin = (uintptr_t)data,
		.size = alloc.len,
	};
	struct fastrpc_req_mmap invalid = map;
	invalid.size = 0;
	errno = 0;
	if (ioctl(rpc, FASTRPC_IOCTL_MMAP, &invalid) != -1 || errno != EINVAL) {
		fputs("zero-size heap mapping was not rejected\n", stderr); goto done;
	}
	invalid = map; invalid.fd = -1;
	errno = 0;
	if (ioctl(rpc, FASTRPC_IOCTL_MMAP, &invalid) != -1 || errno != EINVAL) {
		fputs("invalid-fd heap mapping was not rejected\n", stderr); goto done;
	}
	for (int attempt = 0; attempt < 2; ++attempt) {
		if (ioctl(rpc, FASTRPC_IOCTL_MMAP, &map)) { perror("ADD_PAGES"); goto done; }
		printf("ADD_PAGES mapped %llu bytes at DSP address %#llx\n",
		       (unsigned long long)map.size, (unsigned long long)map.vaddrout);
		if (!map.vaddrout) goto done;
		struct fastrpc_req_munmap unmap = { .vaddrout = map.vaddrout, .size = map.size };
		if (ioctl(rpc, FASTRPC_IOCTL_MUNMAP, &unmap)) { perror("MUNMAP"); goto done; }
		puts("ADD_PAGES unmapped");
	}
	result = 0;
done:
	munmap(data, alloc.len);
	close(alloc.fd);
	return result;
}

int main(int argc, char **argv)
{
	int shell = -1, heap = -1, rpc = -1, result = 1;
	struct stat st;
	struct dma_heap_allocation_data alloc = { .fd_flags = O_RDWR | O_CLOEXEC };
	void *data = MAP_FAILED;
	int allocated = 0;
	uint64_t heap_bytes = 8331264;
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc < 2 || argc > 4 || (argc >= 3 && strcmp(argv[2], "--heap") && strcmp(argv[2], "--signals")) ||
	    (argc == 4 && strcmp(argv[2], "--heap"))) {
		fprintf(stderr, "usage: fastrpc-create VERIFIED_STOCK_UNSIGNED_SHELL [--heap [BYTES]|--signals]\n");
		return 2;
	}
	if (argc == 4) {
		char *end;
		errno = 0;
		heap_bytes = strtoull(argv[3], &end, 10);
		if (errno || !*argv[3] || *end || heap_bytes < 4096 || heap_bytes > 512ULL * 1024 * 1024 || heap_bytes % 4096) {
			fputs("heap size must be page-aligned and between 4 KiB and 512 MiB\n", stderr);
			return 2;
		}
	}
	shell = open(argv[1], O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (shell < 0 || fstat(shell, &st)) { perror("shell"); goto done; }
	if (!S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 2 * 1024 * 1024) {
		fputs("invalid shell size/type\n", stderr); goto done;
	}
	heap = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
	if (heap < 0) { perror("heap"); goto done; }
	alloc.len = st.st_size;
	if (ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &alloc)) { perror("allocate"); goto done; }
	allocated = 1;
	data = mmap(NULL, alloc.len, PROT_READ | PROT_WRITE, MAP_SHARED, alloc.fd, 0);
	if (data == MAP_FAILED) { perror("mmap"); goto done; }
	struct dma_buf_sync sync = { .flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE };
	if (ioctl(alloc.fd, DMA_BUF_IOCTL_SYNC, &sync)) { perror("sync start"); goto done; }
	for (size_t pos = 0; pos < alloc.len;) {
		ssize_t n = read(shell, (char *)data + pos, alloc.len - pos);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) { fputs("incomplete shell read\n", stderr); goto done; }
		pos += n;
	}
	sync.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE;
	if (ioctl(alloc.fd, DMA_BUF_IOCTL_SYNC, &sync)) { perror("sync end"); goto done; }
	rpc = open("/dev/fastrpc-cdsp", O_RDWR | O_CLOEXEC);
	if (rpc < 0) { perror("open RPC"); goto done; }
	struct fastrpc_init_create init = {
		.filelen = alloc.len, .filefd = alloc.fd,
		.attrs = FASTRPC_MODE_UNSIGNED_MODULE, .file = (uintptr_t)data,
	};
	puts("Creating original unsigned shell on CDSP");
	if (ioctl(rpc, FASTRPC_IOCTL_INIT_CREATE, &init)) { perror("CREATE"); goto done; }
	puts("Unsigned shell CREATE accepted");
	uint32_t asid = UINT32_MAX;
	struct fastrpc_invoke_args arg = {
		.ptr = (uintptr_t)&asid, .length = sizeof(asid), .fd = -1,
	};
	struct fastrpc_invoke inv = {
		.handle = 4, .sc = (5U << 24) | (1U << 8), .args = (uintptr_t)&arg,
	};
	if (ioctl(rpc, FASTRPC_IOCTL_INVOKE, &inv)) { perror("getASID"); goto done; }
	printf("DSP getASID returned %u\n", asid);
	if (asid == 0 || asid == UINT32_MAX) goto done;
	if (argc >= 3 && !strcmp(argv[2], "--heap") && heap_probe(rpc, heap, heap_bytes)) goto done;
	if (argc == 3 && !strcmp(argv[2], "--signals")) {
#ifdef FASTRPC_IOCTL_MULTIMODE_INVOKE
		if (signals_probe(rpc)) goto done;
#else
		fputs("signal UAPI missing from build headers\n", stderr); goto done;
#endif
	}
	result = 0;
done:
	if (rpc >= 0 && close(rpc)) { perror("close RPC"); result = 1; }
	if (data != MAP_FAILED) munmap(data, alloc.len);
	if (allocated) close(alloc.fd);
	if (heap >= 0) close(heap);
	if (shell >= 0) close(shell);
	if (!result) puts("CDSP unsigned process and invocation PASS; no inference tested");
	return result;
}
