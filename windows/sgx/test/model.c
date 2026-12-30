// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
/* The SGX and the video decoder of the GMA 500 model for QEMU (windows/gma500-qemu) in a Win32 process: what the model
 * asks of QEMU, and gma500_sgx.inc, its middle part, which build.sh cuts out of the patch. */
#include "model.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define MiB (1u << 20)
#define NANOSECONDS_PER_SECOND 1000000000ll
#undef MIN
#undef MAX
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define guest_error(...) model_error(__VA_ARGS__)
#define unimp(...) model_error(__VA_ARGS__)
#define g_autofree __attribute__((cleanup(free_at)))
#define g_malloc malloc
#define g_malloc0(bytes) calloc(1, bytes)
#define cpu_to_le32(v) (v)
#define le32_to_cpu(v) (v)
#define lduw_le_p(p) (*(const uint16_t *)(p))
#define ldl_le_p(p) (*(const uint32_t *)(p))
#define stw_le_p(p, v) (*(uint16_t *)(p) = (uint16_t)(v))
#define stl_le_p(p, v) (*(uint32_t *)(p) = (v))
#define qemu_clock_get_us(clock) now_us()
#define address_space_ldl_le(space, pa, attributes, result) ldl_le_p((uintptr_t)(pa))
#define address_space_rw(space, pa, attributes, data, bytes, write)                                \
    memory_rw((void *)(uintptr_t)(pa), data, bytes, write)
/* The image's hash is the QEMU device's to check. */
#define qcrypto_hash_digest(...) (-1)
typedef uint32_t hwaddr;
typedef int PCIDevice, VGACommonState, MemoryRegion, QEMUBH, Notifier;
typedef struct timer {
    int64_t due; /* 0: not running */
    void (*expired)(void *);
} QEMUTimer;
typedef struct Gma500State Gma500State;

static unsigned errors;
static CRITICAL_SECTION lock; /* the whole model */
static CONDITION_VARIABLE timers_changed;
static HANDLE line; /* the interrupt line, as an event for its thread */

static void free_at(void *at)
{
    free(*(void **)at);
}
static void __attribute__((format(gnu_printf, 1, 2))) model_error(const char *format, ...)
{
    va_list args;

    errors++;
    printf("model: ");
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    fflush(stdout);
}
static int64_t now_us(void)
{
    LARGE_INTEGER rate, now;

    QueryPerformanceFrequency(&rate);
    QueryPerformanceCounter(&now);
    return now.QuadPart * 1000 / (rate.QuadPart / 1000) + 1;
}
static bool timer_pending(const QEMUTimer *t)
{
    return t->due != 0;
}
static void timer_mod(QEMUTimer *t, int64_t due)
{
    t->due = due;
    WakeConditionVariable(&timers_changed);
}
static void timer_del(QEMUTimer *t)
{
    t->due = 0;
}
static int32_t sextract32(uint32_t v, int start, int length)
{
    return (int32_t)(v << (32 - length - start)) >> (32 - length);
}
static void memory_rw(void *at, void *data, uint32_t bytes, bool write)
{
    memcpy(write ? at : data, write ? data : at, bytes);
}
static void pci_set_irq(PCIDevice *device, int level)
{
    (void)device;
    if (level)
        SetEvent(line);
    else
        ResetEvent(line);
}

#include "gma500_sgx.inc"

static Gma500State chip;
static QEMUTimer ta = {.expired = ta_done}, raster = {.expired = raster_done},
                 twod = {.expired = twod_done}, mk = {.expired = mk_run},
                 ved = {.expired = ved_run};
static char *registers;
static HANDLE threads[2];
static bool stop;
static void (*interrupt)(uint32_t sources);

/* The timers' thread. */
static DWORD WINAPI timers_run(void *unused)
{
    QEMUTimer *const all[] = {&ta, &raster, &twod, &mk, &ved};

    (void)unused;
    EnterCriticalSection(&lock);
    while (!stop) {
        int64_t next = INT64_MAX;

        for (unsigned i = 0; i < ARRAYSIZE(all); i++) {
            if (all[i]->due && all[i]->due <= now_us()) {
                all[i]->due = 0;
                all[i]->expired(&chip);
                next = 0;
            } else if (all[i]->due) {
                next = MIN(next, all[i]->due);
            }
        }
        if (next) {
            const int64_t left = next == INT64_MAX ? 1000000 : next - now_us();

            SleepConditionVariableCS(&timers_changed, &lock,
                                     left > 0 ? (DWORD)((left + 999) / 1000) : 0);
        }
    }
    LeaveCriticalSection(&lock);
    return 0;
}

/* The processor that takes the interrupt: the identity bits go first, then the cores are served. */
static DWORD WINAPI interrupts_run(void *unused)
{
    (void)unused;
    for (;;) {
        uint32_t sources;

        WaitForSingleObject(line, INFINITE);
        if (stop)
            return 0;
        EnterCriticalSection(&lock);
        sources = VDC(&chip, VDC_IIR);
        VDC(&chip, VDC_IIR) = 0;
        vdc_update(&chip);
        LeaveCriticalSection(&lock);
        interrupt(sources);
    }
}

uint32_t model_read(const volatile void *at)
{
    const uint32_t off = (uint32_t)((const volatile char *)at - registers);
    uint32_t value;

    EnterCriticalSection(&lock);
    value = off < SGX_BASE   ? VDC(&chip, off)
            : off < VED_BASE ? sgx_read(&chip, off - SGX_BASE)
                             : ved_read(&chip, off - VED_BASE);
    LeaveCriticalSection(&lock);
    return value;
}

void model_write(uint32_t value, volatile void *at)
{
    const uint32_t off = (uint32_t)((volatile char *)at - registers);

    EnterCriticalSection(&lock);
    if (off < VED_BASE)
        sgx_write(&chip, off - SGX_BASE, value);
    else
        ved_write(&chip, off - VED_BASE, value);
    LeaveCriticalSection(&lock);
}

void *model_start(void (*service)(uint32_t sources))
{
    InitializeCriticalSection(&lock);
    line = CreateEventW(NULL, TRUE, FALSE, NULL);
    /* An access that is not readl or writel faults. */
    registers = VirtualAlloc(NULL, MMIO_BYTES, MEM_RESERVE, PAGE_NOACCESS);
    memset(&chip, 0, sizeof(chip));
    chip.ta_us = 300, chip.raster_us = 1000, chip.mk_us = 5, chip.ved_us = 100;
    chip.ta_timer = &ta, chip.raster_timer = &raster, chip.twod_timer = &twod, chip.mk_timer = &mk;
    chip.ved_timer = &ved;
    VDC(&chip, VDC_IMR) = ~(VDC_SGX | VDC_MSVDX);
    VDC(&chip, VDC_IER) = VDC_SGX | VDC_MSVDX;
    SGX(&chip, SGX_CORE_ID) = 0x01130000;
    SGX(&chip, SGX_CORE_REVISION) = 0x00010201;
    ved_power_on(&chip);
    interrupt = service;
    stop = false;
    threads[0] = CreateThread(NULL, 0, timers_run, NULL, 0, NULL);
    threads[1] = CreateThread(NULL, 0, interrupts_run, NULL, 0, NULL);
    return registers;
}

unsigned model_stop(void)
{
    EnterCriticalSection(&lock);
    stop = true;
    WakeConditionVariable(&timers_changed);
    SetEvent(line);
    LeaveCriticalSection(&lock);
    for (unsigned i = 0; i < 2u; i++) {
        WaitForSingleObject(threads[i], INFINITE);
        CloseHandle(threads[i]);
    }
    CloseHandle(line);
    VirtualFree(registers, 0, MEM_RELEASE);
    DeleteCriticalSection(&lock);
    return errors;
}

void model_fail(unsigned unit, bool fault)
{
    EnterCriticalSection(&lock);
    if (fault)
        chip.fault_unit = unit;
    else
        chip.hang_unit = unit;
    LeaveCriticalSection(&lock);
}
