// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
/* os.h in the Windows 7 kernel. */
#include <ntddk.h>
#include "os.h"

#define TAG 'xgSP'

/* ---- memory ---- */
void *os_alloc(size_t bytes)
{
    void *at = ExAllocatePoolWithTag(NonPagedPool, max(bytes, 1u), TAG);

    if (at)
        RtlZeroMemory(at, bytes);
    return at;
}

void os_free(void *memory)
{
    if (memory)
        ExFreePoolWithTag(memory, TAG);
}

uint32_t os_physical(const void *address)
{
    return MmGetPhysicalAddress((void *)address).LowPart;
}

uint64_t os_memory(void)
{
    PHYSICAL_MEMORY_RANGE *ranges = MmGetPhysicalMemoryRanges();
    uint64_t bytes = 0;

    for (const PHYSICAL_MEMORY_RANGE *r = ranges; r && r->NumberOfBytes.QuadPart; r++)
        bytes += (uint64_t)r->NumberOfBytes.QuadPart;
    if (ranges)
        ExFreePool(ranges);
    return bytes;
}

void os_flush(const void *address, size_t bytes)
{
    const char *at = (const char *)((uintptr_t)address & ~(uintptr_t)63u);

    __asm__ volatile("mfence" ::: "memory");
    for (; at < (const char *)address + bytes; at += 64)
        __asm__ volatile("clflush %0" ::"m"(*at));
    __asm__ volatile("mfence" ::: "memory");
}

/* ---- raised sections and locks ---- */
_Static_assert(sizeof(KSPIN_LOCK) == sizeof(struct os_spin), "a lock is one word");

unsigned os_spin_lock(struct os_spin *lock)
{
    KIRQL level;

    KeAcquireSpinLock((KSPIN_LOCK *)&lock->word, &level);
    return level;
}

void os_spin_unlock(struct os_spin *lock, unsigned level)
{
    KeReleaseSpinLock((KSPIN_LOCK *)&lock->word, (KIRQL)level);
}

unsigned os_raise(void)
{
    return KeRaiseIrqlToDpcLevel();
}

void os_lower(unsigned level)
{
    KeLowerIrql((KIRQL)level);
}

/* No thread changes on a processor inside such a section, so one that has run this thread is past
 * the sections it had. */
void os_raised_sections_end(void)
{
    const KAFFINITY all = KeQueryActiveProcessors();
    KAFFINITY before = 0;
    bool first = true;

    for (KAFFINITY one = 1; one; one <<= 1) {
        KAFFINITY old;

        if (!(all & one))
            continue;
        old = KeSetSystemAffinityThreadEx(one);
        if (first)
            before = old, first = false;
    }
    KeRevertToUserAffinityThreadEx(before);
}

/* ---- events and threads ---- */
_Static_assert(sizeof(KEVENT) <= sizeof(struct os_event), "room for the event");

void os_event_init(struct os_event *event, bool automatic)
{
    KeInitializeEvent((KEVENT *)event, automatic ? SynchronizationEvent : NotificationEvent, FALSE);
}

void os_event_set(struct os_event *event)
{
    KeSetEvent((KEVENT *)event, IO_NO_INCREMENT, FALSE);
}

void os_event_reset(struct os_event *event)
{
    KeClearEvent((KEVENT *)event);
}

bool os_event_wait(struct os_event *event, uint32_t ms)
{
    LARGE_INTEGER time = {.QuadPart = -10000ll * ms};

    return KeWaitForSingleObject(event, Executive, KernelMode, FALSE,
                                 ms == OS_FOREVER ? NULL : &time) == STATUS_SUCCESS;
}

struct os_thread {
    void (*run)(void *);
    void *context;
    void *object;
};

static void NTAPI thread_main(PVOID context)
{
    struct os_thread *t = context;

    KeSetPriorityThread(KeGetCurrentThread(), LOW_REALTIME_PRIORITY);
    t->run(t->context);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

struct os_thread *os_thread_start(void (*run)(void *), void *context)
{
    struct os_thread *t = os_alloc(sizeof(*t));
    OBJECT_ATTRIBUTES attributes;
    HANDLE handle;

    if (!t)
        return NULL;
    t->run = run;
    t->context = context;
    InitializeObjectAttributes(&attributes, NULL, OBJ_KERNEL_HANDLE, NULL, NULL);
    if (!NT_SUCCESS(PsCreateSystemThread(&handle, THREAD_ALL_ACCESS, &attributes, NULL, NULL,
                                         thread_main, t))) {
        os_free(t);
        return NULL;
    }
    (void)ObReferenceObjectByHandle(handle, THREAD_ALL_ACCESS, NULL, KernelMode, &t->object,
                                    NULL); /* cannot fail for a handle just made */
    ZwClose(handle);
    return t;
}

void os_thread_join(struct os_thread *t)
{
    KeWaitForSingleObject(t->object, Executive, KernelMode, FALSE, NULL);
    ObDereferenceObject(t->object);
    os_free(t);
}

/* ---- time and text ---- */
uint64_t os_now(void)
{
    return KeQueryInterruptTime() * 100u;
}

uint64_t os_now_fine(void)
{
    LARGE_INTEGER rate;
    const uint64_t now = (uint64_t)KeQueryPerformanceCounter(&rate).QuadPart;
    const uint64_t hz = (uint64_t)rate.QuadPart;

    return now / hz * 1000000000u + now % hz * 1000000000u / hz;
}

void os_stall(uint32_t us)
{
    for (; us > 50u; us -= 50u)
        KeStallExecutionProcessor(50);
    KeStallExecutionProcessor(us);
}

void os_sleep(uint32_t us)
{
    LARGE_INTEGER time = {.QuadPart = -10ll * us};

    KeDelayExecutionThread(KernelMode, FALSE, &time);
}

/* ntoskrnl's own; the DDK declares neither to a driver. */
int __cdecl _vsnprintf(char *to, size_t room, const char *format, va_list args);

int os_format(char *to, size_t room, const char *format, va_list args)
{
    int written;

    if (!room)
        return 0;
    written = _vsnprintf(to, room, format, args);
    if (written < 0 || (size_t)written >= room)
        written = (int)room - 1;
    to[written] = 0;
    return written;
}

void os_log(const char *format, ...)
{
    va_list args;

    va_start(args, format);
    /* Severity "error" is the one Windows prints without a debug filter. */
    vDbgPrintExWithPrefix("poulsback: ", DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL, format, args);
    va_end(args);
}

/* ---- pages for buffers ---- */
struct os_pages {
    MDL *mdl;
    void *kernel;
    MEMORY_CACHING_TYPE cache;
};

struct os_pages *os_pages_alloc(uint32_t count, bool write_combined)
{
    const PHYSICAL_ADDRESS low = {.QuadPart = 0}, high = {.QuadPart = 0xffffffffll};
    struct os_pages *p = os_alloc(sizeof(*p));

    if (!p)
        return NULL;
    p->cache = write_combined ? MmWriteCombined : MmCached;
    p->mdl = MmAllocatePagesForMdlEx(low, high, low, (SIZE_T)count << PAGE_SHIFT, p->cache,
                                     MM_ALLOCATE_FULLY_REQUIRED);
    if (p->mdl && MmGetMdlByteCount(p->mdl) == count << PAGE_SHIFT)
        return p;
    if (p->mdl) {
        MmFreePagesFromMdl(p->mdl);
        ExFreePool(p->mdl);
    }
    os_free(p);
    return NULL;
}

void os_pages_free(struct os_pages *p)
{
    if (p->kernel)
        MmUnmapLockedPages(p->kernel, p->mdl);
    MmFreePagesFromMdl(p->mdl);
    ExFreePool(p->mdl);
    os_free(p);
}

uint32_t os_pages_physical(const struct os_pages *p, uint32_t index)
{
    return (uint32_t)MmGetMdlPfnArray(p->mdl)[index] << PAGE_SHIFT;
}

void *os_pages_kernel(struct os_pages *p)
{
    if (!p->kernel)
        p->kernel = MmMapLockedPagesSpecifyCache(p->mdl, KernelMode, p->cache, NULL, FALSE,
                                                 NormalPagePriority);
    return p->kernel;
}

void *os_pages_map(struct os_pages *p)
{
    void *view = NULL;

    __try { /* a user view raises instead of failing */
        view = MmMapLockedPagesSpecifyCache(p->mdl, UserMode, p->cache, NULL, FALSE,
                                            NormalPagePriority);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return view;
}

void os_pages_unmap(struct os_pages *p, void *view)
{
    MmUnmapLockedPages(view, p->mdl);
}

/* ---- the current process ---- */
uint32_t os_process(void)
{
    return (uint32_t)(uintptr_t)PsGetCurrentProcessId();
}

void *os_user_event(uint32_t handle)
{
    void *event = NULL;

    if (!NT_SUCCESS(ObReferenceObjectByHandle((HANDLE)(uintptr_t)handle, EVENT_MODIFY_STATE,
                                              *ExEventObjectType, UserMode, &event, NULL)))
        return NULL;
    return event;
}

void os_user_event_set(void *event)
{
    KeSetEvent(event, IO_NO_INCREMENT, FALSE);
}

void os_user_event_put(void *event)
{
    ObDereferenceObject(event);
}

/* ---- the C library's part that ntoskrnl of Windows 7 may lack ---- */
int __cdecl memcmp(const void *a, const void *b, size_t bytes)
{
    const unsigned char *x = a, *y = b;

    for (; bytes; bytes--, x++, y++)
        if (*x != *y)
            return *x - *y;
    return 0;
}
