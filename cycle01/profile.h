/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
 * SPDX-License-Identifier: MIT
 */
/* Optional CPU profiling of the calling render thread only, in user space.
 * Keep aggregate counts and ELF-relative offsets within the chosen Mesa. */
#define _GNU_SOURCE
#include <errno.h>
#include <link.h>
#include <linux/perf_event.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

enum { BIN = 16, PAGES = 64 };
static int fd = -1;
static size_t page, limit;
static uintptr_t base;
static struct perf_event_mmap_page *ring;
static int mesa(struct dl_phdr_info *obj, size_t size, void *unused)
{
    (void)size;
    (void)unused;
    if (!strstr(obj->dlpi_name, "libgallium-poulsback"))
        return 0;
    base = obj->dlpi_addr;
    for (unsigned i = 0; i < obj->dlpi_phnum; i++) {
        const ElfW(Phdr) *p = &obj->dlpi_phdr[i];
        if (p->p_type == PT_LOAD && (p->p_flags & PF_X) && limit < p->p_vaddr + p->p_memsz)
            limit = p->p_vaddr + p->p_memsz;
    }
    return 1;
}

static void profile_begin(FILE *f)
{
    if (!dl_iterate_phdr(mesa, NULL) || !limit || limit > 64u * 1024 * 1024) {
        fprintf(f, "E library 0\n");
        return;
    }
    page = (size_t)sysconf(_SC_PAGESIZE);
    struct perf_event_attr ev = {.size = sizeof(ev),
                                 .type = PERF_TYPE_SOFTWARE,
                                 .config = PERF_COUNT_SW_CPU_CLOCK,
                                 .sample_period = 5000000u,
                                 .sample_type = PERF_SAMPLE_IP,
                                 .exclude_kernel = 1,
                                 .exclude_hv = 1,
                                 .disabled = 1};
    fd = (int)syscall(SYS_perf_event_open, &ev, 0, -1, -1, PERF_FLAG_FD_CLOEXEC);
    if (fd < 0) {
        fprintf(f, "E open %d\n", errno);
        return;
    }
    ring = mmap(NULL, page * (1 + PAGES), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (ring == MAP_FAILED) {
        fprintf(f, "E mmap %d\n", errno);
        close(fd);
        fd = -1;
        return;
    }
    if (ioctl(fd, PERF_EVENT_IOC_ENABLE, 0) < 0)
        fprintf(f, "E enable %d\n", errno);
}
static void profile_end(FILE *f)
{
    if (fd < 0)
        return;
    if (ioctl(fd, PERF_EVENT_IOC_DISABLE, 0) < 0)
        fprintf(f, "E disable %d\n", errno);
    uint64_t end = ring->data_head;
    __sync_synchronize();
    size_t bins = (limit + BIN - 1) / BIN;
    unsigned int *hist = calloc(bins, sizeof(*hist));
    if (!hist || end >= page * PAGES || ring->data_offset != page)
        fprintf(f, "E size 0\n");
    else {
        unsigned total = 0, in = 0;
        uint8_t *data = (uint8_t *)ring + page;
        for (size_t pos = 0; pos + sizeof(struct perf_event_header) <= end;) {
            struct perf_event_header h;
            memcpy(&h, data + pos, sizeof(h));
            if (h.size < sizeof(h) || pos + h.size > end) {
                fprintf(f, "E header 0\n");
                break;
            }
            if (h.type == PERF_RECORD_LOST)
                fprintf(f, "E lost 0\n");
            if (h.type == PERF_RECORD_SAMPLE && h.size == sizeof(h) + 8) {
                uint64_t ip;
                memcpy(&ip, data + pos + sizeof(h), 8);
                total++;
                if (ip >= base && ip - base < limit) {
                    hist[(ip - base) / BIN]++;
                    in++;
                }
            }
            pos += h.size;
        }
        fprintf(f, "P %u %u\n", total, in);
        for (size_t i = 0; i < bins; i++)
            if (hist[i])
                fprintf(f, "H %zx %u\n", i * BIN, hist[i]);
    }
    free(hist);
    munmap(ring, page * (1 + PAGES));
    close(fd);
    fd = -1;
}
