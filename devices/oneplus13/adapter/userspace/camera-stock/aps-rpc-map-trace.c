// SPDX-License-Identifier: MIT
// Opt-in mapping observer for the hash-pinned stock libcdsprpc.so. Patch its
// own imported ioctl slot, not process-wide dispatch. All requests and return
// values are preserved; no model, invocation or image contents are recorded.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static int (*original_ioctl)(int, int, ...);
static atomic_uint events;
static void buffer_size(int rpc, int fd)
{
    struct stat s;
    if (fd >= 0 && !fstat(fd, &s))
        fprintf(stderr, "RPCMAP buffer rpc=%d fd=%d inode=%llu allocated=%llu\n", rpc, fd,
            (unsigned long long)s.st_ino, (unsigned long long)s.st_size);
}
struct rpc_map { int32_t fd; uint32_t flags; uint64_t in, bytes, out; };
struct rpc_mem_map { int32_t version, fd, offset; uint32_t flags;
    uint64_t in, bytes, out; int32_t attrs, reserved[4]; };
struct rpc_mem_unmap { int32_t version, fd; uint64_t remote, bytes; int32_t reserved[5]; };
_Static_assert(sizeof(struct rpc_map) == 32, "mmap ABI");
_Static_assert(sizeof(struct rpc_mem_map) == 64, "memmap ABI");
_Static_assert(sizeof(struct rpc_mem_unmap) == 48, "memunmap ABI");

static int traced_ioctl(int fd, int request, ...)
{
    va_list ap; va_start(ap, request); void *arg = va_arg(ap, void *); va_end(ap);
    int rc = original_ioctl(fd, request, arg);
    int saved = errno;
    unsigned cmd = (unsigned)request, number = cmd & 255, size = (cmd >> 16) & 0x3fff;
    if (((cmd >> 8) & 255) == 'R' && arg) {
        unsigned event = atomic_fetch_add(&events, 1);
        if (event < 4096) {
            if (number == 6 && size == 32) {
                struct rpc_map m; memcpy(&m, arg, sizeof(m));
                buffer_size(fd, m.fd);
                fprintf(stderr, "RPCMAP mmap rpc=%d fd=%d flags=%x bytes=%llu remote=%llx rc=%d errno=%d\n",
                    fd, m.fd, m.flags, (unsigned long long)m.bytes, (unsigned long long)m.out, rc, rc < 0 ? saved : 0);
            } else if (number == 7 && size == 16) {
                uint64_t m[2]; memcpy(m, arg, sizeof(m));
                fprintf(stderr, "RPCMAP munmap rpc=%d remote=%llx bytes=%llu rc=%d errno=%d\n",
                    fd, (unsigned long long)m[0], (unsigned long long)m[1], rc, rc < 0 ? saved : 0);
            } else if (number == 10 && size == 64) {
                struct rpc_mem_map m; memcpy(&m, arg, sizeof(m));
                buffer_size(fd, m.fd);
                fprintf(stderr, "RPCMAP memmap rpc=%d fd=%d flags=%x bytes=%llu remote=%llx rc=%d errno=%d\n",
                    fd, m.fd, m.flags, (unsigned long long)m.bytes, (unsigned long long)m.out, rc, rc < 0 ? saved : 0);
            } else if (number == 11 && size == 48) {
                struct rpc_mem_unmap m; memcpy(&m, arg, sizeof(m));
                fprintf(stderr, "RPCMAP memunmap rpc=%d fd=%d remote=%llx bytes=%llu rc=%d errno=%d\n",
                    fd, m.fd, (unsigned long long)m.remote, (unsigned long long)m.bytes, rc, rc < 0 ? saved : 0);
            } else if (event < 20 || rc < 0) {
                fprintf(stderr, "RPCMAP other rpc=%d command=%x rc=%d errno=%d\n", fd, cmd, rc, rc < 0 ? saved : 0);
            }
        } else if (event == 4096) fputs("RPCMAP trace limit reached\n", stderr);
    }
    errno = saved;
    return rc;
}

__attribute__((visibility("hidden"))) int aps_rpc_map_trace(void *library)
{
    void *symbol = dlsym(library, "remote_mmap64");
    Dl_info info = {0};
    if (!symbol || !dladdr(symbol, &info) || !info.dli_fbase || !info.dli_fname ||
        strcmp(info.dli_fname, "/vendor/lib64/libcdsprpc.so") || original_ioctl) return -1;
    // R_AARCH64_JUMP_SLOT ioctl@LIBC in the runner's exact pinned library.
    void **slot = (void **)((char *)info.dli_fbase + 0x74518);
    original_ioctl = (int (*)(int, int, ...))*slot;
    if (!original_ioctl) return -1;
    long size = sysconf(_SC_PAGESIZE);
    if (size <= 0) return -1;
    uintptr_t page = (uintptr_t)slot & ~((uintptr_t)size - 1);
    if (mprotect((void *)page, (size_t)size, PROT_READ | PROT_WRITE)) return -1;
    *slot = (void *)traced_ioctl;
    if (mprotect((void *)page, (size_t)size, PROT_READ)) return -1;
    fprintf(stderr, "RPCMAP observer installed for %s\n", info.dli_fname);
    return 0;
}
