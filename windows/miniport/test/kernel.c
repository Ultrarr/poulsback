/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* Loads the built poulsback.sys into an ordinary process: maps the image, gives it stand-ins for the
 * kernel functions it imports and for dxgkrnl, and registers. Physical addresses are the process's
 * own. The SGX's registers are the model's of ../../sgx/test once kernel_model() was called; without
 * it the chip has no SGX that the driver knows. */
#include "kernel.h"

int __cdecl vprintf(const char *, __builtin_va_list);
int __cdecl _vsnprintf(char *, SIZE_T, const char *, __builtin_va_list);
void *__cdecl fopen(const char *, const char *);
SIZE_T __cdecl fread(void *, SIZE_T, SIZE_T, void *);
int __cdecl strcmp(const char *, const char *);
__declspec(dllimport) HANDLE WINAPI CreateThread(void *, SIZE_T, void *, void *, ULONG, void *);
__declspec(dllimport) BOOL WINAPI ResetEvent(HANDLE);
__declspec(dllimport) void WINAPI ExitThread(ULONG);
__declspec(dllimport) BOOL WINAPI VirtualFree(void *, SIZE_T, ULONG);
__declspec(dllimport) BOOL WINAPI CloseHandle(HANDLE);
__declspec(dllimport) ULONG WINAPI TlsAlloc(void);
__declspec(dllimport) void *WINAPI TlsGetValue(ULONG);
__declspec(dllimport) BOOL WINAPI TlsSetValue(ULONG, void *);
__declspec(dllimport) void WINAPI AcquireSRWLockShared(void **);
__declspec(dllimport) void WINAPI ReleaseSRWLockShared(void **);
__declspec(dllimport) void WINAPI AcquireSRWLockExclusive(void **);
__declspec(dllimport) void WINAPI ReleaseSRWLockExclusive(void **);
__declspec(dllimport) BOOL WINAPI QueryPerformanceCounter(LARGE_INTEGER *);
__declspec(dllimport) BOOL WINAPI QueryPerformanceFrequency(LARGE_INTEGER *);
__declspec(dllimport) ULONGLONG WINAPI GetTickCount64(void);
__declspec(dllimport) BOOL WINAPI DuplicateHandle(HANDLE, HANDLE, HANDLE, HANDLE *, ULONG, BOOL,
                                                  ULONG);

/* ---- Hardware ---- */

ULONG regs[(512 << 10) / 4], gtt[PB_GTT_ENTRIES], cursor[64 * 64];
int failures, checks;

/* The interrupt line and what it runs, on a thread that is no other. */
HANDLE irq_signal;
static volatile LONG dpc_queued, dpc_running;
static void NTAPI flush_dpcs(void)
{
    while (dpc_queued || dpc_running)
        Sleep(1);
}
static struct kernel_model model;
static UCHAR *model_regs;

static UCHAR *page(ULONG pfn)
{
    return (UCHAR *)(pfn << PAGE_SHIFT);
}

static BOOLEAN pipe_runs(ULONG r)
{
    return regs[(0x70008 + (r & 0x1000)) / 4] >> 31;
}

/* A read of a stopped pipe may stop the machine. Linux reads the control of a plane and PIPECONF. */
static ULONG NTAPI read_register(volatile ULONG *p)
{
    ULONG r = (p - regs) * 4;

    if (p < regs || p >= regs + ARRAYSIZE(regs))
        return *p;
    if (model_regs && (r >> 16 == 4 || r >> 16 == 5))
        return model.read(model_regs + r);
    if (r >> 12 == 0x70 || r >> 12 == 0x71)
        CHECK(pipe_runs(r) || (r & 0xfff) == 8 || (r & 0xfff) == 0x180 || r == 0x71400);
    if (r == 0x61200)
        return regs[0x61204 / 4] & 1 ? 0xc0000000u : 0;
    return *p;
}

static void NTAPI write_register(volatile ULONG *p, ULONG value)
{
    ULONG r = (p - regs) * 4;

    /* The panel's power locks its clock, timing, port and scaler. */
    if (r == 0x6018 || r == 0x6048 || (r >= 0x61000 && r < 0x61018) || r == 0x61180 || r == 0x61230)
        CHECK(!(regs[0x61204 / 4] & 1) && !pipe_runs(0x1000));
    if (p < regs || p >= regs + ARRAYSIZE(regs))
        *p = value;
    else if (model_regs && (r >> 16 == 4 || r >> 16 == 5))
        model.write(value, model_regs + r);
    else if (r == 0x20a4)
        InterlockedAnd((volatile LONG *)p, ~value);
    else if (r == 0x20a0) {
        *p = value;
        if (irq_signal)
            SetEvent(irq_signal);
    } else if (r == 0x71024)
        *p = (value & 0xffff0000) | (*p & 0xffff & ~value);
    else
        *p = value;
}

/* A graphics mode of the video BIOS: SHOWN_W by SHOWN_H between borders on the panel. */
void firmware(ULONG shown_w, ULONG shown_h)
{
    ULONG x = (W - shown_w) / 2, y = (H - shown_h) / 2;

    RtlZeroMemory(regs, sizeof(regs));
    regs[0x2020 / 4] = STOLEN_PA + (8 << 20) - (256 << 10) + 1;
    regs[0x6018 / 4] = 0xd8021203;
    regs[0x61000 / 4] = 1793 << 16 | (shown_w - 1);
    regs[0x61004 / 4] = (1793 - x) << 16 | (shown_w + x - 1);
    regs[0x61008 / 4] = (1696 - x) << 16 | (1631 - x);
    regs[0x6100c / 4] = 777 << 16 | (shown_h - 1);
    regs[0x61010 / 4] = (777 - y) << 16 | (shown_h + y - 1);
    regs[0x61014 / 4] = (769 - y) << 16 | (768 - y);
    regs[0x6101c / 4] = (shown_w - 1) << 16 | (shown_h - 1);
    regs[0x61180 / 4] = 0xc0308300;
    regs[0x61204 / 4] = 1;
    regs[0x61230 / 4] = 0x00002668;
    regs[0x61254 / 4] = 0x3d093d08;
    regs[0x71008 / 4] = 0xc0000000;
    regs[0x71180 / 4] = 0x99000000;
    regs[0x71400 / 4] = 0xa1c4008e;
    regs[0x71414 / 4] = 0x400;
}

/* The video BIOS's table with the panel as the third of its kind. */
static UCHAR rom[64 << 10];
static void put(ULONG at, ULONG value, ULONG bytes)
{
    RtlCopyMemory(rom + at, &value, bytes);
}
static void make_rom(void)
{
    ULONG base = 0xae0 + 48, options = base + 22, panels = options + 3 + 4;
    ULONG timing = panels + 3 + 2 * 74 + 46;

    RtlCopyMemory(rom + 0xae0, "$VBT", 4);
    put(0xae0 + 28, 48, 4);
    put(base + 18, 22, 2);
    put(base + 20, panels + 3 + 1184 - base, 2);
    put(options, 40 | 4 << 8, 3);
    put(options + 3, 2, 1);
    put(panels, 42 | 1184 << 8, 3);
    put(timing + 2, W & 255, 1);
    put(timing + 4, W >> 8 << 4, 1);
    put(timing + 5, H & 255, 1);
    put(timing + 7, H >> 8 << 4, 1);
}
static void *NTAPI map_io(PHYSICAL_ADDRESS pa, SIZE_T bytes, MEMORY_CACHING_TYPE cache)
{
    UNREFERENCED_PARAMETER(cache);
    CHECK(pa.QuadPart == 0xc0000 && bytes == sizeof(rom));
    return rom;
}
static void NTAPI unmap_io(void *va, SIZE_T bytes)
{
    CHECK(va == rom && bytes == sizeof(rom));
}

/* ---- Kernel ---- */

ULONG log_quiet;
static ULONG NTAPI dbg_vprint(const char *prefix, ULONG component, ULONG level, const char *format,
                              __builtin_va_list args)
{
    UNREFERENCED_PARAMETER(component);
    UNREFERENCED_PARAMETER(level);
    if (!log_quiet) {
        printf("%s", prefix);
        vprintf(format, args);
    }
    return 0;
}
static ULONG __cdecl dbg_print(ULONG component, ULONG level, const char *format, ...)
{
    __builtin_va_list args;

    UNREFERENCED_PARAMETER(component);
    UNREFERENCED_PARAMETER(level);
    __builtin_va_start(args, format);
    if (!log_quiet)
        vprintf(format, args);
    __builtin_va_end(args);
    return 0;
}

LONG pool_blocks;
/* Whole pages start on a page, as in the kernel. */
static void *NTAPI pool_alloc(POOL_TYPE type, SIZE_T bytes, ULONG tag)
{
    BOOLEAN pages = bytes && !(bytes & (PAGE_SIZE - 1));
    UCHAR *p = pages ? VirtualAlloc(NULL, bytes, 0x3000, 4) : calloc(1, bytes);

    UNREFERENCED_PARAMETER(type);
    UNREFERENCED_PARAMETER(tag);
    CHECK(!!p);
    memset(p, 0xa5, bytes); /* pool memory is not zero */
    InterlockedIncrement(&pool_blocks);
    return p;
}
static void NTAPI pool_free(void *p, ULONG tag)
{
    UNREFERENCED_PARAMETER(tag);
    InterlockedDecrement(&pool_blocks);
    if ((ULONG)p & (PAGE_SIZE - 1))
        free(p);
    else
        VirtualFree(p, 0, 0x8000);
}

/* ---- IRQL: a raised section holds SECTIONS, which a change of processor takes whole ---- */
static ULONG irql_slot;
static void *sections;

static KIRQL irql(void)
{
    return (KIRQL)(ULONG)TlsGetValue(irql_slot);
}
static KIRQL FASTCALL raise(KIRQL level)
{
    KIRQL old = irql();

    CHECK(level >= old);
    if (old < DISPATCH_LEVEL && level >= DISPATCH_LEVEL)
        AcquireSRWLockShared(&sections);
    TlsSetValue(irql_slot, (void *)(ULONG)level);
    return old;
}
static KIRQL NTAPI raise_dpc(void)
{
    return raise(max(irql(), DISPATCH_LEVEL));
}
static void FASTCALL lower(KIRQL level)
{
    KIRQL old = irql();

    CHECK(level <= old);
    TlsSetValue(irql_slot, (void *)(ULONG)level);
    if (old >= DISPATCH_LEVEL && level < DISPATCH_LEVEL)
        ReleaseSRWLockShared(&sections);
}
static void FASTCALL spin_at_dpc(PKSPIN_LOCK lock)
{
    CHECK(irql() >= DISPATCH_LEVEL);
    while (InterlockedExchange((volatile LONG *)lock, 1))
        Sleep(0);
}
static void FASTCALL spin_from_dpc(PKSPIN_LOCK lock)
{
    InterlockedExchange((volatile LONG *)lock, 0);
}
static KIRQL FASTCALL spin_acquire(PKSPIN_LOCK lock)
{
    KIRQL old = raise_dpc();

    spin_at_dpc(lock);
    return old;
}
static void FASTCALL spin_release(PKSPIN_LOCK lock, KIRQL old)
{
    spin_from_dpc(lock);
    lower(old);
}
static KAFFINITY NTAPI processors(void)
{
    return 3;
}
static KAFFINITY NTAPI set_affinity(KAFFINITY to)
{
    UNREFERENCED_PARAMETER(to);
    CHECK(irql() < DISPATCH_LEVEL);
    AcquireSRWLockExclusive(&sections);
    ReleaseSRWLockExclusive(&sections);
    return 0;
}
static void NTAPI revert_affinity(KAFFINITY to)
{
    CHECK(!to);
}
static void FASTCALL mutex_acquire(PFAST_MUTEX m)
{
    CHECK(irql() < DISPATCH_LEVEL);
    while (InterlockedExchange((volatile LONG *)&m->Owner, 1))
        Sleep(0);
}
static void FASTCALL mutex_release(PFAST_MUTEX m)
{
    InterlockedExchange((volatile LONG *)&m->Owner, 0);
}

/* An event's or a thread's Win32 handle lives in the kernel object's first word. */
static void NTAPI init_event(PKEVENT e, EVENT_TYPE type, BOOLEAN state)
{
    *(HANDLE *)e = CreateEventA(NULL, type == NotificationEvent, state, NULL);
}
static LONG NTAPI set_event(PKEVENT e, KPRIORITY boost, BOOLEAN wait)
{
    UNREFERENCED_PARAMETER(boost);
    UNREFERENCED_PARAMETER(wait);
    return SetEvent(*(HANDLE *)e);
}
static void NTAPI clear_event(PKEVENT e)
{
    ResetEvent(*(HANDLE *)e);
}
static NTSTATUS NTAPI wait_object(void *object, KWAIT_REASON r, KPROCESSOR_MODE m, BOOLEAN a,
                                  PLARGE_INTEGER timeout)
{
    UNREFERENCED_PARAMETER(r);
    UNREFERENCED_PARAMETER(m);
    UNREFERENCED_PARAMETER(a);
    CHECK(irql() < DISPATCH_LEVEL || (timeout && !timeout->QuadPart));
    return WaitForSingleObject(*(HANDLE *)object,
                               timeout ? ((ULONG)-timeout->LowPart + 9999) / 10000 : ~0u)
               ? STATUS_TIMEOUT
               : STATUS_SUCCESS;
}

struct thread_start {
    PKSTART_ROUTINE routine;
    void *context;
};
static ULONG WINAPI thread_main(void *p)
{
    struct thread_start s = *(struct thread_start *)p;

    free(p);
    s.routine(s.context);
    return 0;
}
static NTSTATUS NTAPI create_thread(PHANDLE handle, ULONG access, POBJECT_ATTRIBUTES attributes,
                                    HANDLE process, PCLIENT_ID id, PKSTART_ROUTINE routine,
                                    void *context)
{
    struct thread_start *s = calloc(1, sizeof(*s));

    UNREFERENCED_PARAMETER(access);
    UNREFERENCED_PARAMETER(attributes);
    UNREFERENCED_PARAMETER(process);
    UNREFERENCED_PARAMETER(id);
    s->routine = routine;
    s->context = context;
    *handle = CreateThread(NULL, 0, thread_main, s, 0, NULL);
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI exit_thread(NTSTATUS status)
{
    ExitThread(status);
    return status;
}
/* An object is a cell with a handle of its own, for an event of the process too. */
static NTSTATUS NTAPI reference(HANDLE handle, ULONG access, void *type, KPROCESSOR_MODE mode,
                                void **object, void *information)
{
    HANDLE *cell = calloc(1, sizeof(*cell));

    UNREFERENCED_PARAMETER(access);
    UNREFERENCED_PARAMETER(type);
    UNREFERENCED_PARAMETER(mode);
    UNREFERENCED_PARAMETER(information);
    if (!DuplicateHandle((HANDLE)-1, handle, (HANDLE)-1, cell, 0, FALSE, 2)) {
        free(cell);
        return STATUS_INVALID_HANDLE;
    }
    *object = cell;
    return STATUS_SUCCESS;
}
static LONG FASTCALL dereference(void *object)
{
    if (object) { /* the device's file is none */
        CloseHandle(*(HANDLE *)object);
        free(object);
    }
    return 0;
}
static NTSTATUS NTAPI close(HANDLE handle)
{
    if (handle)
        CloseHandle(handle);
    return STATUS_SUCCESS;
}
static void *NTAPI current_thread(void)
{
    return &irql_slot;
}
static HANDLE NTAPI current_process(void)
{
    return (HANDLE)4;
}
static NTSTATUS NTAPI delay(KPROCESSOR_MODE mode, BOOLEAN alertable, PLARGE_INTEGER time)
{
    UNREFERENCED_PARAMETER(mode);
    UNREFERENCED_PARAMETER(alertable);
    CHECK(irql() < DISPATCH_LEVEL && time->QuadPart < 0);
    Sleep(((ULONG)-time->LowPart + 9999) / 10000);
    return STATUS_SUCCESS;
}
LONG counter_jump;
static LARGE_INTEGER NTAPI counter(PLARGE_INTEGER rate)
{
    LARGE_INTEGER now, hz;

    QueryPerformanceFrequency(&hz);
    if (rate)
        *rate = hz;
    QueryPerformanceCounter(&now);
    now.QuadPart += counter_jump * hz.QuadPart;
    return now;
}
static ULONGLONG NTAPI interrupt_time(void)
{
    return GetTickCount64() / 16 * 160000; /* a clock tick is 16 ms */
}
static KPRIORITY NTAPI set_priority(PKTHREAD thread, KPRIORITY priority)
{
    UNREFERENCED_PARAMETER(thread);
    return priority;
}

/* A window holds copies of its pages: they are read at the map and written back at the unmap. */
LONG windows_mapped;
static void *NTAPI map_reserve(SIZE_T bytes, ULONG tag)
{
    UNREFERENCED_PARAMETER(tag);
    return VirtualAlloc(NULL, bytes, 0x3000, 4);
}
static void NTAPI map_free(void *va, ULONG tag)
{
    UNREFERENCED_PARAMETER(tag);
    VirtualFree(va, 0, 0x8000);
}
static void *NTAPI map_pages(void *va, ULONG tag, PMDL mdl, MEMORY_CACHING_TYPE cache)
{
    ULONG pages = MmGetMdlByteCount(mdl) >> PAGE_SHIFT;

    UNREFERENCED_PARAMETER(tag);
    UNREFERENCED_PARAMETER(cache);
    CHECK(pages && pages <= PB_WINDOW_PAGES && (mdl->MdlFlags & MDL_PAGES_LOCKED));
    for (ULONG i = 0; i < pages; i++)
        RtlCopyMemory((UCHAR *)va + i * PAGE_SIZE, page(MmGetMdlPfnArray(mdl)[i]), PAGE_SIZE);
    windows_mapped++;
    return va;
}
static void NTAPI unmap_pages(void *va, ULONG tag, PMDL mdl)
{
    UNREFERENCED_PARAMETER(tag);
    for (ULONG i = 0; i < MmGetMdlByteCount(mdl) >> PAGE_SHIFT; i++)
        RtlCopyMemory(page(MmGetMdlPfnArray(mdl)[i]), (UCHAR *)va + i * PAGE_SIZE, PAGE_SIZE);
    windows_mapped--;
}
static PHYSICAL_ADDRESS NTAPI physical(void *va)
{
    PHYSICAL_ADDRESS pa = {.LowPart = (ULONG)va};

    return pa;
}
static PHYSICAL_MEMORY_RANGE *NTAPI physical_ranges(void)
{
    PHYSICAL_MEMORY_RANGE *r = pool_alloc(NonPagedPool, 2 * sizeof(*r), 0);

    memset(r, 0, 2 * sizeof(*r));
    r->NumberOfBytes.QuadPart = 1ll << 30;
    return r;
}

/* Every view of pages is the pages themselves. */
static LONG views;
static PMDL NTAPI pages_alloc(PHYSICAL_ADDRESS low, PHYSICAL_ADDRESS high, PHYSICAL_ADDRESS skip,
                              SIZE_T bytes, MEMORY_CACHING_TYPE cache, ULONG flags)
{
    ULONG pages = bytes >> PAGE_SHIFT;
    MDL *mdl = pool_alloc(NonPagedPool, sizeof(*mdl) + pages * sizeof(PFN_NUMBER) + 1, 0);
    UCHAR *at = VirtualAlloc(NULL, bytes, 0x3000, 4);

    UNREFERENCED_PARAMETER(low);
    UNREFERENCED_PARAMETER(high);
    UNREFERENCED_PARAMETER(skip);
    UNREFERENCED_PARAMETER(cache);
    CHECK(at && flags == MM_ALLOCATE_FULLY_REQUIRED && irql() < DISPATCH_LEVEL);
    MmInitializeMdl(mdl, NULL, bytes);
    for (ULONG i = 0; i < pages; i++)
        MmGetMdlPfnArray(mdl)[i] = ((ULONG)at >> PAGE_SHIFT) + i;
    return mdl;
}
static void NTAPI pages_free(PMDL mdl)
{
    VirtualFree(page(MmGetMdlPfnArray(mdl)[0]), 0, 0x8000);
}
static void *NTAPI view_map(PMDL mdl, KPROCESSOR_MODE mode, MEMORY_CACHING_TYPE cache, void *base,
                            ULONG bug_check, ULONG priority)
{
    UNREFERENCED_PARAMETER(mode);
    UNREFERENCED_PARAMETER(cache);
    UNREFERENCED_PARAMETER(priority);
    CHECK(!base && !bug_check && irql() < DISPATCH_LEVEL);
    InterlockedIncrement(&views);
    return page(MmGetMdlPfnArray(mdl)[0]);
}
static void NTAPI view_unmap(void *va, PMDL mdl)
{
    CHECK(va == page(MmGetMdlPfnArray(mdl)[0]));
    InterlockedDecrement(&views);
}
/* libgcc's */
unsigned long long __cdecl __udivdi3(unsigned long long, unsigned long long);
unsigned long long __cdecl __umoddi3(unsigned long long, unsigned long long);
static unsigned long long NTAPI divide(unsigned long long a, unsigned long long b)
{
    return __udivdi3(a, b);
}
static unsigned long long NTAPI modulo(unsigned long long a, unsigned long long b)
{
    return __umoddi3(a, b);
}

ULONG test_hang, armed = 1, sgx_permission = 1, video_permission;
static NTSTATUS NTAPI open_key(PHANDLE key, ULONG access, POBJECT_ATTRIBUTES attributes)
{
    UNREFERENCED_PARAMETER(access);
    UNREFERENCED_PARAMETER(attributes);
    *key = NULL;
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI query_value(HANDLE key, PUNICODE_STRING name, ULONG class, void *out,
                                  ULONG bytes, PULONG got)
{
    KEY_VALUE_PARTIAL_INFORMATION *value = out;
    const ULONG *setting = name->Buffer[0] == 'A'   ? &armed
                           : name->Buffer[0] == 'T' ? &test_hang
                           : name->Buffer[0] == 'V' ? &video_permission
                                                    : &sgx_permission;

    UNREFERENCED_PARAMETER(key);
    CHECK(class == KeyValuePartialInformation);
    CHECK(bytes >= FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + 4);
    value->Type = REG_DWORD;
    value->DataLength = 4;
    RtlCopyMemory(value->Data, setting, 4);
    *got = bytes;
    return STATUS_SUCCESS;
}
static void NTAPI init_string(PUNICODE_STRING string, PCWSTR text)
{
    USHORT n = 0;

    while (text[n])
        n++;
    string->Buffer = (WCHAR *)text;
    string->Length = n * 2;
    string->MaximumLength = n * 2 + 2;
}
static SIZE_T NTAPI compare_memory(const void *a, const void *b, SIZE_T bytes)
{
    SIZE_T n = 0;

    while (n < bytes && ((const UCHAR *)a)[n] == ((const UCHAR *)b)[n])
        n++;
    return n;
}
static ULONG unflushed;
ULONG log_strings;
static NTSTATUS NTAPI set_value(HANDLE key, PUNICODE_STRING name, ULONG index, ULONG type,
                                void *data, ULONG bytes)
{
    UNREFERENCED_PARAMETER(key);
    UNREFERENCED_PARAMETER(index);
    if (name->Buffer[0] == 'L') {
        const WCHAR *text = data;

        CHECK(type == REG_MULTI_SZ && irql() < DISPATCH_LEVEL);
        CHECK(bytes >= 2 && !text[bytes / 2 - 1] && (bytes == 2 || !text[bytes / 2 - 2]));
        log_strings = 0;
        for (ULONG i = 0; i < bytes / 2; i++)
            log_strings += !text[i];
        return STATUS_SUCCESS;
    }
    CHECK((name->Buffer[0] == 'A' || name->Buffer[0] == 'S' || name->Buffer[0] == 'V') &&
          type == REG_DWORD && bytes == 4);
    RtlCopyMemory(name->Buffer[0] == 'A'   ? &armed
                  : name->Buffer[0] == 'S' ? &sgx_permission
                                           : &video_permission,
                  data, 4);
    unflushed = 1;
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI delete_value(HANDLE key, PUNICODE_STRING name)
{
    UNREFERENCED_PARAMETER(key);
    CHECK(name->Buffer[0] == 'S' && irql() == PASSIVE_LEVEL);
    sgx_permission = SGX_DELETED;
    unflushed = 1;
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI flush_key(HANDLE key)
{
    UNREFERENCED_PARAMETER(key);
    unflushed = 0;
    return STATUS_SUCCESS;
}

/* ---- Registration ---- */

DRIVER_INITIALIZATION_DATA ddi;
static NTSTATUS NTAPI load_driver(PUNICODE_STRING name)
{
    UNREFERENCED_PARAMETER(name);
    return STATUS_IMAGE_ALREADY_LOADED;
}
static NTSTATUS NTAPI device_pointer(PUNICODE_STRING name, ULONG access, PFILE_OBJECT *file,
                                     PDEVICE_OBJECT *device)
{
    UNREFERENCED_PARAMETER(name);
    UNREFERENCED_PARAMETER(access);
    *file = NULL;
    *device = NULL;
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI register_driver(PDRIVER_OBJECT driver, PUNICODE_STRING path,
                                      DRIVER_INITIALIZATION_DATA *data)
{
    UNREFERENCED_PARAMETER(driver);
    UNREFERENCED_PARAMETER(path);
    ddi = *data;
    return STATUS_SUCCESS;
}
static IRP irp;
static PIRP NTAPI build_ioctl(ULONG code, PDEVICE_OBJECT device, void *in, ULONG in_bytes,
                              void *out, ULONG out_bytes, BOOLEAN internal, PKEVENT event,
                              PIO_STATUS_BLOCK io)
{
    UNREFERENCED_PARAMETER(device);
    UNREFERENCED_PARAMETER(in);
    UNREFERENCED_PARAMETER(in_bytes);
    UNREFERENCED_PARAMETER(event);
    UNREFERENCED_PARAMETER(io);
    CHECK(code == 0x23003f && internal && out_bytes == sizeof(void *));
    *(void **)out = register_driver;
    return &irp;
}
static NTSTATUS FASTCALL call_driver(PDEVICE_OBJECT device, PIRP request)
{
    UNREFERENCED_PARAMETER(device);
    CHECK(request == &irp);
    return STATUS_SUCCESS;
}
static void NTAPI stall(ULONG us)
{
    UNREFERENCED_PARAMETER(us);
}

/* No test makes the driver fault. */
static void unexpected(void)
{
    printf("the driver raised an exception\n");
    exit(1);
}

static void *event_type;

static const struct {
    const char *name;
    void *function;
} exports[] = {
    {"DbgPrintEx", dbg_print},
    {"ExAcquireFastMutex", mutex_acquire},
    {"ExAllocatePoolWithTag", pool_alloc},
    {"ExEventObjectType", &event_type},
    {"ExFreePoolWithTag", pool_free},
    {"ExReleaseFastMutex", mutex_release},
    {"IoBuildDeviceIoControlRequest", build_ioctl},
    {"IoGetDeviceObjectPointer", device_pointer},
    {"IofCallDriver", call_driver},
    {"KeClearEvent", clear_event},
    {"KeDelayExecutionThread", delay},
    {"KeGetCurrentThread", current_thread},
    {"KeGetCurrentIrql", irql},
    {"KeFlushQueuedDpcs", flush_dpcs},
    {"KeInitializeEvent", init_event},
    {"KeQueryActiveProcessors", processors},
    {"KeQueryInterruptTime", interrupt_time},
    {"KeQueryPerformanceCounter", counter},
    {"KeRaiseIrqlToDpcLevel", raise_dpc},
    {"KeRevertToUserAffinityThreadEx", revert_affinity},
    {"KeSetEvent", set_event},
    {"KeSetPriorityThread", set_priority},
    {"KeSetSystemAffinityThreadEx", set_affinity},
    {"KeStallExecutionProcessor", stall},
    {"KeWaitForSingleObject", wait_object},
    {"KefAcquireSpinLockAtDpcLevel", spin_at_dpc},
    {"KefReleaseSpinLockFromDpcLevel", spin_from_dpc},
    {"KfAcquireSpinLock", spin_acquire},
    {"KfLowerIrql", lower},
    {"KfRaiseIrql", raise},
    {"KfReleaseSpinLock", spin_release},
    {"MmAllocateMappingAddress", map_reserve},
    {"MmAllocatePagesForMdlEx", pages_alloc},
    {"MmFreeMappingAddress", map_free},
    {"MmFreePagesFromMdl", pages_free},
    {"MmGetPhysicalAddress", physical},
    {"MmGetPhysicalMemoryRanges", physical_ranges},
    {"MmMapIoSpace", map_io},
    {"MmMapLockedPagesSpecifyCache", view_map},
    {"MmMapLockedPagesWithReservedMapping", map_pages},
    {"MmUnmapIoSpace", unmap_io},
    {"MmUnmapLockedPages", view_unmap},
    {"MmUnmapReservedMapping", unmap_pages},
    {"ObReferenceObjectByHandle", reference},
    {"ObfDereferenceObject", dereference},
    {"PsCreateSystemThread", create_thread},
    {"PsGetCurrentProcessId", current_process},
    {"PsTerminateSystemThread", exit_thread},
    {"READ_REGISTER_ULONG", read_register},
    {"RtlCompareMemory", compare_memory},
    {"RtlInitUnicodeString", init_string},
    {"WRITE_REGISTER_ULONG", write_register},
    {"ZwClose", close},
    {"ZwDeleteValueKey", delete_value},
    {"ZwFlushKey", flush_key},
    {"ZwLoadDriver", load_driver},
    {"ZwOpenKey", open_key},
    {"ZwQueryValueKey", query_value},
    {"ZwSetValueKey", set_value},
    {"_aulldiv", divide},
    {"_aullrem", modulo},
    {"_except_handler3", unexpected},
    {"_vsnprintf", _vsnprintf},
    {"memcpy", memcpy},
    {"memmove", memmove},
    {"memset", memset},
    {"strchr", strchr},
    {"strcmp", strcmp},
    {"strlen", strlen},
    {"vDbgPrintExWithPrefix", dbg_vprint},
};

static void *resolve(const char *name)
{
    for (ULONG i = 0; i < ARRAYSIZE(exports); i++)
        if (!strcmp(exports[i].name, name))
            return exports[i].function;
    printf("import %s has no stand-in\n", name);
    exit(1);
}

#define AT(type, offset) ((type *)(image + (offset)))
static DRIVER_INITIALIZE *load(const char *path)
{
    static UCHAR file[1 << 20];
    void *f = fopen(path, "rb");
    UCHAR *image;
    ULONG pe, optional, sections, delta, at;

    if (!f || !fread(file, 1, sizeof(file), f)) {
        printf("cannot read %s\n", path);
        exit(1);
    }
    pe = *(ULONG *)(file + 60);
    optional = pe + 24;
    image = VirtualAlloc(NULL, *(ULONG *)(file + optional + 56), 0x3000, 0x40);
    RtlCopyMemory(image, file, *(ULONG *)(file + optional + 60));
    sections = optional + *(USHORT *)(file + pe + 20);
    for (ULONG i = 0; i < *(USHORT *)(file + pe + 6); i++) {
        const ULONG *s = (ULONG *)(file + sections + i * 40 + 8); /* sizes and addresses */

        RtlCopyMemory(image + s[1], file + s[3], min(s[0], s[2]));
    }
    delta = (ULONG)image - *(ULONG *)(file + optional + 28);
    at = *AT(ULONG, optional + 96 + 5 * 8);
    for (ULONG end = at + *AT(ULONG, optional + 100 + 5 * 8); at < end; at += *AT(ULONG, at + 4))
        for (ULONG i = 8; i < *AT(ULONG, at + 4); i += 2)
            if (*AT(USHORT, at + i) >> 12 == 3)
                *AT(ULONG, *AT(ULONG, at) + (*AT(USHORT, at + i) & 0xfff)) += delta;
    for (at = *AT(ULONG, optional + 96 + 8); *AT(ULONG, at + 12); at += 20)
        for (ULONG t = *AT(ULONG, at + 16); *AT(ULONG, t); t += 4)
            *AT(void *, t) = resolve(AT(char, *AT(ULONG, t) + 2));
    return (DRIVER_INITIALIZE *)(image + *AT(ULONG, optional + 16));
}

/* ---- dxgkrnl ---- */

HANDLE adapter;
static struct {
    CM_RESOURCE_LIST list;
    CM_PARTIAL_RESOURCE_DESCRIPTOR more[4];
} resources;
DXGKARGCB_NOTIFY_INTERRUPT_DATA events[KERNEL_EVENTS];
volatile LONG event_count;
static HANDLE event_signal;

static NTSTATUS APIENTRY cb_device_information(HANDLE handle, PDXGK_DEVICE_INFO info)
{
    UNREFERENCED_PARAMETER(handle);
    info->TranslatedResourceList = &resources.list;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY cb_map(HANDLE handle, PHYSICAL_ADDRESS pa, ULONG length, BOOLEAN io,
                                BOOLEAN user, MEMORY_CACHING_TYPE cache, PVOID *va)
{
    UNREFERENCED_PARAMETER(handle);
    UNREFERENCED_PARAMETER(cache);
    CHECK(!io && !user);
    if (pa.LowPart == MMIO_PA)
        *va = regs;
    else if (pa.LowPart == GTT_PA && length <= sizeof(gtt))
        *va = gtt;
    else if (pa.LowPart > APERTURE_PA && pa.LowPart < APERTURE_PA + (8 << 20) &&
             length == sizeof(cursor))
        *va = cursor;
    else
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY cb_unmap(HANDLE handle, PVOID va)
{
    UNREFERENCED_PARAMETER(handle);
    CHECK(va == regs || va == gtt || va == cursor);
    return STATUS_SUCCESS;
}
static USHORT gmch = 0x30;
static NTSTATUS APIENTRY cb_config(HANDLE handle, ULONG type, PVOID buffer, ULONG offset,
                                   ULONG length, PULONG got)
{
    static const ULONG stolen = STOLEN_PA;

    UNREFERENCED_PARAMETER(handle);
    CHECK(type == DXGK_WHICHSPACE_CONFIG);
    CHECK((offset == 0x5c && length == 4) || (offset == 0x52 && length == 2));
    RtlCopyMemory(buffer, offset == 0x5c ? (const void *)&stolen : &gmch, length);
    *got = length;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY cb_config_write(HANDLE handle, ULONG type, PVOID buffer, ULONG offset,
                                         ULONG length, PULONG got)
{
    UNREFERENCED_PARAMETER(handle);
    CHECK(type == DXGK_WHICHSPACE_CONFIG && offset == 0x52 && length == 2);
    RtlCopyMemory(&gmch, buffer, 2);
    CHECK(gmch == 0x34);
    *got = length;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY cb_synchronize(HANDLE handle, PKSYNCHRONIZE_ROUTINE routine, PVOID context,
                                        ULONG message, PBOOLEAN result)
{
    UNREFERENCED_PARAMETER(handle);
    UNREFERENCED_PARAMETER(message);
    *result = routine(context);
    return STATUS_SUCCESS;
}
static void APIENTRY cb_interrupt(const HANDLE handle, DXGKARGCB_NOTIFY_INTERRUPT_DATA *data)
{
    UNREFERENCED_PARAMETER(handle);
    events[event_count % KERNEL_EVENTS] = *data;
    InterlockedIncrement(&event_count);
    SetEvent(event_signal);
}
static BOOLEAN APIENTRY cb_dpc(HANDLE handle)
{
    UNREFERENCED_PARAMETER(handle);
    InterlockedExchange(&dpc_queued, 1);
    SetEvent(irq_signal);
    return TRUE;
}
static void APIENTRY cb_notify_dpc(HANDLE handle)
{
    UNREFERENCED_PARAMETER(handle);
}
/* Unless a test has handles of its own they are the driver's pointers. */
void *(*handle_data)(ULONG handle);
static void *APIENTRY cb_handle_data(const DXGKARGCB_GETHANDLEDATA *args)
{
    return handle_data ? handle_data(args->hObject) : (void *)args->hObject;
}

volatile LONG sgx_line, sgx_interrupts;
/* The SGX's and the decoder's interrupt and every DPC. A test raises the vblank by its own call. */
static ULONG WINAPI irq_main(void *unused)
{
    UNREFERENCED_PARAMETER(unused);
    for (;;) {
        WaitForSingleObject(irq_signal, ~0u);
        for (;;) {
            KIRQL old;

            if (sgx_line)
                InterlockedOr((volatile LONG *)&regs[0x20a4 / 4], 1 << 18);
            if (regs[0x20a4 / 4] & regs[0x20a0 / 4] & 3u << 18) {
                old = raise(DISPATCH_LEVEL + 3);
                sgx_interrupts++;
                CHECK(ddi.DxgkDdiInterruptRoutine(adapter, 0));
                lower(old);
            } else if (!dpc_queued) {
                break;
            }
            dpc_running = 1;
            if (InterlockedExchange(&dpc_queued, 0)) {
                old = raise(DISPATCH_LEVEL);
                ddi.DxgkDdiDpcRoutine(adapter);
                lower(old);
            }
            dpc_running = 0;
        }
    }
}
static void __cdecl model_line(ULONG sources)
{
    InterlockedOr((volatile LONG *)&regs[0x20a4 / 4], sources);
    SetEvent(irq_signal);
}
void kernel_model(const struct kernel_model *m)
{
    model = *m;
    model_regs = model.start(model_line);
}

const DXGKARGCB_NOTIFY_INTERRUPT_DATA *next_event(LONG after)
{
    while (event_count <= after)
        if (WaitForSingleObject(event_signal, 10000)) {
            printf("no event %ld\n", after);
            exit(1);
        }
    return &events[after % KERNEL_EVENTS];
}

/* ---- Start ---- */

NTSTATUS(APIENTRY *vidpn_interface)(const D3DKMDT_HVIDPN, const DXGK_VIDPN_INTERFACE_VERSION,
                                    const DXGK_VIDPN_INTERFACE **);

ULONG starts;
BOOLEAN start(void)
{
    DXGKRNL_INTERFACE dxgk = {
        .Size = sizeof(dxgk),
        .DxgkCbGetDeviceInformation = cb_device_information,
        .DxgkCbMapMemory = cb_map,
        .DxgkCbUnmapMemory = cb_unmap,
        .DxgkCbReadDeviceSpace = cb_config,
        .DxgkCbWriteDeviceSpace = cb_config_write,
        .DxgkCbSynchronizeExecution = cb_synchronize,
        .DxgkCbNotifyInterrupt = cb_interrupt,
        .DxgkCbQueueDpc = cb_dpc,
        .DxgkCbNotifyDpc = cb_notify_dpc,
        .DxgkCbGetHandleData = cb_handle_data,
        .DxgkCbQueryVidPnInterface = vidpn_interface,
    };
    static const struct {
        UCHAR type;
        ULONG pa, bytes;
    } ranges[] = {{CmResourceTypeMemory, MMIO_PA, 512 << 10},
                  {CmResourceTypePort, 0xc000, 8},
                  {CmResourceTypeMemory, APERTURE_PA, 256 << 20},
                  {CmResourceTypeMemory, GTT_PA, 256 << 10}};
    DXGK_START_INFO info = {0};
    ULONG sources = 0, children = 0;

    resources.list.Count = 1;
    resources.list.List[0].PartialResourceList.Count = ARRAYSIZE(ranges);
    for (ULONG i = 0; i < ARRAYSIZE(ranges); i++) {
        CM_PARTIAL_RESOURCE_DESCRIPTOR *d =
            &resources.list.List[0].PartialResourceList.PartialDescriptors[i];
        d->Type = ranges[i].type;
        d->u.Memory.Start.LowPart = ranges[i].pa;
        d->u.Memory.Length = ranges[i].bytes;
    }
    if (ddi.DxgkDdiStartDevice(adapter, &info, &dxgk, &sources, &children))
        return FALSE;
    CHECK(sources == 1 && children == 1);
    starts++;
    return TRUE;
}

static DRIVER_INITIALIZE *entry;
void kernel_entry(void)
{
    UNICODE_STRING path;

    init_string(&path, L"\\Registry\\poulsback");
    CHECK(entry(NULL, &path) == STATUS_SUCCESS && ddi.Version == DXGKDDI_INTERFACE_VERSION_WIN7);
    CHECK(!unflushed);
}

void kernel_start(const char *path)
{
    irql_slot = TlsAlloc();
    event_signal = CreateEventA(NULL, FALSE, FALSE, NULL);
    irq_signal = CreateEventA(NULL, FALSE, FALSE, NULL);
    CloseHandle(CreateThread(NULL, 0, irq_main, NULL, 0, NULL));
    entry = load(path);
    make_rom();
    kernel_entry();
    CHECK(ddi.DxgkDdiAddDevice(NULL, &adapter) == STATUS_SUCCESS);
}
