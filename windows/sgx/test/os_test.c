// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
/* os.h in a Win32 process, whose addresses are the physical ones. It stops at a sleep, a lock taken
 * twice or a free of pages in a raised section. */
#include "../os.h"
#include <stdio.h>
#include <stdlib.h>
#include <windows.h>

static __thread unsigned raised;
static SRWLOCK sections = SRWLOCK_INIT; /* shared by raised sections */

static void fail(const char *what)
{
    printf("os_test: %s\n", what);
    fflush(stdout);
    abort();
}
#define EXPECT(x) ((x) ? (void)0 : fail(#x))

/* ---- memory: every block has guard bytes, and freed ones stay poisoned for a while ---- */
struct block {
    size_t bytes;
    unsigned magic;
    bool pages;
};
#define MAGIC 0x53475842u
#define GUARD 0xa5u
static volatile LONG blocks;

void *os_alloc(size_t bytes)
{
    const bool pages = bytes && !(bytes & 4095u);
    char *at;

    if (pages) {
        at = VirtualAlloc(NULL, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    } else {
        struct block *b = calloc(1, sizeof(*b) + bytes + 16u);

        if (b) {
            *b = (struct block){bytes, MAGIC, false};
            memset((char *)(b + 1) + bytes, GUARD, 16u);
        }
        at = b ? (char *)(b + 1) : NULL;
    }
    if (at)
        InterlockedIncrement(&blocks);
    return at;
}

void os_free(void *memory)
{
    static void *old[1024];
    static volatile LONG turn;
    struct block *b = (struct block *)memory - 1;

    if (!memory)
        return;
    InterlockedDecrement(&blocks);
    if (!((uintptr_t)memory & 4095u)) {
        EXPECT(VirtualFree(memory, 0, MEM_RELEASE));
        return;
    }
    EXPECT(b->magic == MAGIC);
    for (unsigned i = 0; i < 16u; i++)
        EXPECT(((unsigned char *)memory)[b->bytes + i] == GUARD);
    b->magic = 0;
    memset(memory, 0xdd, b->bytes);
    free(InterlockedExchangePointer(&old[(unsigned)InterlockedIncrement(&turn) % 1024u], b));
}

long os_test_blocks(void)
{
    return blocks;
}

uint32_t os_physical(const void *address)
{
    return (uint32_t)(uintptr_t)address;
}

uint64_t os_memory(void)
{
    return 1ull << 30;
}

void os_flush(const void *address, size_t bytes)
{
    (void)address, (void)bytes;
    __sync_synchronize();
}

/* ---- raised sections and locks ---- */
unsigned os_raise(void)
{
    if (!raised)
        AcquireSRWLockShared(&sections);
    return raised++;
}

void os_lower(unsigned level)
{
    EXPECT(raised == level + 1u);
    raised = level;
    if (!raised)
        ReleaseSRWLockShared(&sections);
}

void os_raised_sections_end(void)
{
    EXPECT(!raised);
    AcquireSRWLockExclusive(&sections);
    ReleaseSRWLockExclusive(&sections);
}

unsigned os_spin_lock(struct os_spin *lock)
{
    const unsigned level = os_raise();
    const uintptr_t self = GetCurrentThreadId();

    EXPECT(__atomic_load_n(&lock->word, __ATOMIC_RELAXED) != self);
    while (!__sync_bool_compare_and_swap(&lock->word, 0, self))
        SwitchToThread();
    return level;
}

void os_spin_unlock(struct os_spin *lock, unsigned level)
{
    EXPECT(lock->word == GetCurrentThreadId());
    __atomic_store_n(&lock->word, 0, __ATOMIC_RELEASE);
    os_lower(level);
}

/* ---- events and threads ---- */
struct event {
    SRWLOCK lock;
    CONDITION_VARIABLE changed;
    bool set, automatic;
};
_Static_assert(sizeof(struct event) <= sizeof(struct os_event), "room for the event");

void os_event_init(struct os_event *event, bool automatic)
{
    *(struct event *)event = (struct event){.automatic = automatic};
}

void os_event_set(struct os_event *event)
{
    struct event *e = (struct event *)event;

    AcquireSRWLockExclusive(&e->lock);
    e->set = true;
    WakeAllConditionVariable(&e->changed);
    ReleaseSRWLockExclusive(&e->lock);
}

void os_event_reset(struct os_event *event)
{
    struct event *e = (struct event *)event;

    AcquireSRWLockExclusive(&e->lock);
    e->set = false;
    ReleaseSRWLockExclusive(&e->lock);
}

bool os_event_wait(struct os_event *event, uint32_t ms)
{
    struct event *e = (struct event *)event;
    const uint64_t end = os_now() + ms * 1000000ull; /* as Windows, it may end a step early */
    bool set;

    EXPECT(!raised);
    AcquireSRWLockExclusive(&e->lock);
    while (!e->set) {
        const uint64_t now = os_now_fine();

        if (ms != OS_FOREVER && os_now() >= end)
            break;
        SleepConditionVariableSRW(&e->changed, &e->lock,
                                  ms == OS_FOREVER ? INFINITE
                                  : now < end      ? (DWORD)((end - now) / 1000000u) + 1u
                                                   : 1u,
                                  0);
    }
    set = e->set;
    if (set && e->automatic)
        e->set = false;
    ReleaseSRWLockExclusive(&e->lock);
    return set;
}

struct os_thread {
    void (*run)(void *);
    void *context;
    HANDLE handle;
};

static DWORD WINAPI thread_main(void *context)
{
    struct os_thread *t = context;

    t->run(t->context);
    EXPECT(!raised);
    return 0;
}

struct os_thread *os_thread_start(void (*run)(void *), void *context)
{
    struct os_thread *t = calloc(1, sizeof(*t));

    *t = (struct os_thread){.run = run, .context = context};
    t->handle = CreateThread(NULL, 0, thread_main, t, 0, NULL);
    EXPECT(t->handle);
    return t;
}

void os_thread_join(struct os_thread *t)
{
    EXPECT(!raised);
    WaitForSingleObject(t->handle, INFINITE);
    CloseHandle(t->handle);
    free(t);
}

/* ---- time and text ---- */
static uint64_t skipped;

void os_test_skip(unsigned seconds)
{
    skipped += seconds * 1000000000ull;
}

uint64_t os_now_fine(void)
{
    static LARGE_INTEGER rate;
    LARGE_INTEGER now;

    if (!rate.QuadPart)
        QueryPerformanceFrequency(&rate);
    QueryPerformanceCounter(&now);
    return skipped + (uint64_t)(now.QuadPart / rate.QuadPart) * 1000000000u +
           (uint64_t)(now.QuadPart % rate.QuadPart) * 1000000000u / (uint64_t)rate.QuadPart;
}

uint64_t os_now(void)
{
    return os_now_fine() / OS_NOW_STEP * OS_NOW_STEP;
}

void os_stall(uint32_t us)
{
    const uint64_t end = os_now_fine() + us * 1000ull;

    while (os_now_fine() < end)
        SwitchToThread();
}

void os_sleep(uint32_t us)
{
    EXPECT(!raised);
    Sleep((us + 999u) / 1000u);
}

int os_format(char *to, size_t room, const char *format, va_list args)
{
    int written = __mingw_vsnprintf(to, room, format, args);

    return written < 0 ? 0 : (size_t)written >= room ? (int)room - 1 : written;
}

void os_log(const char *format, ...)
{
    char line[1200];
    va_list args;

    va_start(args, format);
    os_format(line, sizeof(line), format, args);
    va_end(args);
    fputs(line, stdout);
    fflush(stdout);
}

/* ---- pages, with a second view for the client ---- */
struct os_pages {
    HANDLE section;
    size_t bytes;
    char *kernel;
    volatile LONG views;
};

struct os_pages *os_pages_alloc(uint32_t count, bool write_combined)
{
    struct os_pages *p = calloc(1, sizeof(*p));

    (void)write_combined;
    p->bytes = count * 4096u;
    p->section =
        CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, (DWORD)p->bytes, NULL);
    p->kernel = p->section ? MapViewOfFile(p->section, FILE_MAP_ALL_ACCESS, 0, 0, 0) : NULL;
    if (!p->kernel) {
        if (p->section)
            CloseHandle(p->section);
        free(p);
        return NULL;
    }
    InterlockedIncrement(&blocks);
    return p;
}

void os_pages_free(struct os_pages *p)
{
    EXPECT(!raised && !p->views);
    UnmapViewOfFile(p->kernel);
    CloseHandle(p->section);
    free(p);
    InterlockedDecrement(&blocks);
}

uint32_t os_pages_physical(const struct os_pages *p, uint32_t index)
{
    EXPECT(index < p->bytes / 4096u);
    return (uint32_t)(uintptr_t)p->kernel + index * 4096u;
}

void *os_pages_kernel(struct os_pages *p)
{
    return p->kernel;
}

void *os_pages_map(struct os_pages *p)
{
    EXPECT(!raised);
    InterlockedIncrement(&p->views);
    return MapViewOfFile(p->section, FILE_MAP_WRITE, 0, 0, 0);
}

void os_pages_unmap(struct os_pages *p, void *view)
{
    EXPECT(!raised);
    UnmapViewOfFile(view);
    InterlockedDecrement(&p->views);
}

uint32_t os_process(void)
{
    return GetCurrentProcessId();
}

void *os_user_event(uint32_t handle)
{
    HANDLE copy = NULL;

    DuplicateHandle(GetCurrentProcess(), (HANDLE)(uintptr_t)handle, GetCurrentProcess(), &copy, 0,
                    FALSE, DUPLICATE_SAME_ACCESS);
    return copy;
}

void os_user_event_set(void *event)
{
    SetEvent(event);
}

void os_user_event_put(void *event)
{
    CloseHandle(event);
}
