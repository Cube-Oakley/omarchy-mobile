// tsamp PID SECONDS [HZ]: samples every thread of PID with perf_event
// (cpu-clock, user+kernel callchains); prints "time_ms tid ip ip ..." lines.
#define _GNU_SOURCE
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <stdint.h>

#define PAGES 64
struct ring { int fd; struct perf_event_mmap_page *meta; char *data; size_t size; };

static long now_ms(void) { struct timespec t; clock_gettime(CLOCK_REALTIME, &t); return t.tv_sec * 1000L + t.tv_nsec / 1000000; }

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    int pid = atoi(argv[1]); double secs = atof(argv[2]); int hz = argc > 3 ? atoi(argv[3]) : 1000;
    char path[64]; snprintf(path, sizeof path, "/proc/%d/task", pid);
    DIR *d = opendir(path); if (!d) return 1;
    struct ring rings[512]; int n = 0; struct dirent *e;
    long page = sysconf(_SC_PAGESIZE);
    // CLOCK_MONOTONIC for sample times, offset to wall clock
    struct timespec mono; clock_gettime(CLOCK_MONOTONIC, &mono);
    long offset = now_ms() - (mono.tv_sec * 1000L + mono.tv_nsec / 1000000);
    while ((e = readdir(d)) && n < 512) {
        if (e->d_name[0] == '.') continue;
        struct perf_event_attr a; memset(&a, 0, sizeof a);
        a.size = sizeof a; a.type = PERF_TYPE_SOFTWARE; a.config = PERF_COUNT_SW_CPU_CLOCK;
        a.freq = 1; a.sample_freq = hz;
        a.sample_type = PERF_SAMPLE_TID | PERF_SAMPLE_TIME | PERF_SAMPLE_CALLCHAIN;
        a.use_clockid = 1; a.clockid = CLOCK_MONOTONIC;
        a.sample_max_stack = 64;
        int fd = syscall(SYS_perf_event_open, &a, atoi(e->d_name), -1, -1, 0);
        if (fd < 0) continue;
        void *m = mmap(NULL, (PAGES + 1) * page, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (m == MAP_FAILED) { close(fd); continue; }
        rings[n].fd = fd; rings[n].meta = m; rings[n].data = (char *)m + page; rings[n].size = PAGES * page; n++;
    }
    closedir(d);
    fprintf(stderr, "threads %d\n", n);
    long end = now_ms() + (long)(secs * 1000);
    while (1) {
        int last = now_ms() >= end;
        for (int i = 0; i < n; i++) {
            struct ring *r = &rings[i];
            uint64_t head = __atomic_load_n(&r->meta->data_head, __ATOMIC_ACQUIRE), tail = r->meta->data_tail;
            while (tail < head) {
                struct perf_event_header h; char buf[4096];
                size_t off = tail % r->size;
                for (size_t k = 0; k < sizeof h; k++) ((char *)&h)[k] = r->data[(off + k) % r->size];
                if (h.size > sizeof buf) { tail += h.size; continue; }
                for (size_t k = 0; k < h.size; k++) buf[k] = r->data[(off + k) % r->size];
                if (h.type == PERF_RECORD_SAMPLE) {
                    uint32_t *pt = (uint32_t *)(buf + sizeof h);
                    uint64_t *p = (uint64_t *)(buf + sizeof h + 8);
                    uint64_t t = p[0], nr = p[1];
                    printf("%ld %u", (long)(t / 1000000) + offset, pt[1]);
                    for (uint64_t k = 0; k < nr; k++) printf(" %lx", (unsigned long)p[2 + k]);
                    printf("\n");
                }
                tail += h.size;
            }
            __atomic_store_n(&r->meta->data_tail, tail, __ATOMIC_RELEASE);
        }
        if (last) break;
        usleep(20000);
    }
    return 0;
}
