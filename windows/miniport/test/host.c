/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* Runs the built poulsback.sys in an ordinary process: maps the image, gives it stand-ins for the
 * kernel functions it imports and for dxgkrnl, a few display registers and some physical pages,
 * then calls its DDIs in the order Windows does. usage: host.exe poulsback.sys */
#include "../miniport.h"

/* The C library and Win32, without their headers: those collide with the kernel's. */
int __cdecl printf(const char *, ...);
int __cdecl vprintf(const char *, __builtin_va_list);
void *__cdecl fopen(const char *, const char *);
SIZE_T __cdecl fread(void *, SIZE_T, SIZE_T, void *);
void *__cdecl calloc(SIZE_T, SIZE_T);
void __cdecl free(void *);
int __cdecl strcmp(const char *, const char *);
__declspec(noreturn) void __cdecl exit(int);
__declspec(dllimport) void *WINAPI VirtualAlloc(void *, SIZE_T, ULONG, ULONG);
__declspec(dllimport) HANDLE WINAPI CreateThread(void *, SIZE_T, void *, void *, ULONG, void *);
__declspec(dllimport) HANDLE WINAPI CreateEventA(void *, BOOL, BOOL, const char *);
__declspec(dllimport) BOOL WINAPI SetEvent(HANDLE);
__declspec(dllimport) BOOL WINAPI ResetEvent(HANDLE);
__declspec(dllimport) ULONG WINAPI WaitForSingleObject(HANDLE, ULONG);
__declspec(dllimport) void WINAPI ExitThread(ULONG);
__declspec(dllimport) void WINAPI Sleep(ULONG);

static int failures, checks;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(x)) {                                                                                \
            failures++;                                                                            \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #x);                                         \
        }                                                                                          \
    } while (0)

/* ---- Hardware ---- */

#define W 1600
#define H 768
#define MMIO_PA 0xd0000000u
#define APERTURE_PA 0xc0000000u
#define GTT_PA 0xd0100000u
#define STOLEN_PA 0xbf800000u
#define PFN0 0x10000u
#define PAGES 8192u

static ULONG regs[(512 << 10) / 4], gtt[PB_GTT_ENTRIES], cursor[64 * 64];
static UCHAR *memory; /* PAGES pages from page frame PFN0 */

static UCHAR *page(ULONG pfn)
{
    CHECK(pfn >= PFN0 && pfn < PFN0 + PAGES);
    return memory + ((pfn - PFN0) << PAGE_SHIFT);
}

static ULONG NTAPI read_register(volatile ULONG *p)
{
    ULONG r = (p - regs) * 4;

    if (p < regs || p >= regs + ARRAYSIZE(regs))
        return *p;
    if (r == 0x71008)
        return (*p & 0x80000000u) | (*p & 0x80000000u) >> 1;
    return *p;
}

static void NTAPI write_register(volatile ULONG *p, ULONG value)
{
    ULONG r = (p - regs) * 4;

    if (p < regs || p >= regs + ARRAYSIZE(regs))
        *p = value;
    else if (r == 0x20a4)
        *p &= ~value;
    else if (r == 0x71024)
        *p = (value & 0xffff0000) | (*p & 0xffff & ~value);
    else
        *p = value;
}

static void firmware(void)
{
    RtlZeroMemory(regs, sizeof(regs));
    regs[0x2020 / 4] = STOLEN_PA + (8 << 20) - (256 << 10) + 1;
    regs[0x61180 / 4] = 0xc0000300;
    regs[0x61000 / 4] = 1759 << 16 | (W - 1);
    regs[0x6100c / 4] = 790 << 16 | (H - 1);
    regs[0x6101c / 4] = 639 << 16 | 479;
    regs[0x61230 / 4] = 0x80000000;
    regs[0x71008 / 4] = 0x80000000;
}

/* ---- Kernel ---- */

static ULONG log_quiet;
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

static LONG pool_blocks;
static void *NTAPI pool_alloc(POOL_TYPE type, SIZE_T bytes, ULONG tag)
{
    UCHAR *p = calloc(1, bytes);

    UNREFERENCED_PARAMETER(type);
    UNREFERENCED_PARAMETER(tag);
    for (SIZE_T i = 0; i < bytes; i++)
        p[i] = 0xa5; /* pool memory is not zero */
    InterlockedIncrement(&pool_blocks);
    return p;
}
static void NTAPI pool_free(void *p, ULONG tag)
{
    UNREFERENCED_PARAMETER(tag);
    InterlockedDecrement(&pool_blocks);
    free(p);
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
    UNREFERENCED_PARAMETER(timeout);
    if (WaitForSingleObject(*(HANDLE *)object, 10000)) {
        printf("a wait did not end\n");
        exit(1);
    }
    return STATUS_SUCCESS;
}

static volatile LONG spin;
static KIRQL FASTCALL spin_acquire(PKSPIN_LOCK lock)
{
    UNREFERENCED_PARAMETER(lock);
    while (InterlockedExchange(&spin, 1))
        Sleep(0);
    return 0;
}
static void FASTCALL spin_release(PKSPIN_LOCK lock, KIRQL irql)
{
    UNREFERENCED_PARAMETER(lock);
    UNREFERENCED_PARAMETER(irql);
    InterlockedExchange(&spin, 0);
}

static HANDLE thread_object;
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
    *handle = thread_object = CreateThread(NULL, 0, thread_main, s, 0, NULL);
    return STATUS_SUCCESS;
}
static NTSTATUS NTAPI exit_thread(NTSTATUS status)
{
    ExitThread(status);
    return status;
}
static NTSTATUS NTAPI reference(HANDLE handle, ULONG access, void *type, KPROCESSOR_MODE mode,
                                void **object, void *information)
{
    UNREFERENCED_PARAMETER(handle);
    UNREFERENCED_PARAMETER(access);
    UNREFERENCED_PARAMETER(type);
    UNREFERENCED_PARAMETER(mode);
    UNREFERENCED_PARAMETER(information);
    *object = &thread_object;
    return STATUS_SUCCESS;
}
static LONG FASTCALL dereference(void *object)
{
    UNREFERENCED_PARAMETER(object);
    return 0;
}
static NTSTATUS NTAPI close(HANDLE handle)
{
    UNREFERENCED_PARAMETER(handle);
    return STATUS_SUCCESS;
}
static void *NTAPI current_thread(void)
{
    return &thread_object;
}
static KPRIORITY NTAPI set_priority(PKTHREAD thread, KPRIORITY priority)
{
    UNREFERENCED_PARAMETER(thread);
    return priority;
}

/* A window holds copies of its pages: they are read at the map and written back at the unmap. */
static LONG windows_mapped;
static void *NTAPI map_reserve(SIZE_T bytes, ULONG tag)
{
    UNREFERENCED_PARAMETER(tag);
    return VirtualAlloc(NULL, bytes, 0x3000, 4);
}
static void NTAPI map_free(void *va, ULONG tag)
{
    UNREFERENCED_PARAMETER(va);
    UNREFERENCED_PARAMETER(tag);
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
    PHYSICAL_ADDRESS pa = {.LowPart = PFN0 << PAGE_SHIFT};

    UNREFERENCED_PARAMETER(va);
    return pa; /* the scratch page is the first one */
}

static ULONG test_hang;
static NTSTATUS NTAPI open_key(PHANDLE key, ULONG access, POBJECT_ATTRIBUTES attributes)
{
    UNREFERENCED_PARAMETER(access);
    UNREFERENCED_PARAMETER(attributes);
    *key = NULL;
    return test_hang ? STATUS_SUCCESS : STATUS_OBJECT_NAME_NOT_FOUND;
}
static NTSTATUS NTAPI query_value(HANDLE key, PUNICODE_STRING name, ULONG class, void *out,
                                  ULONG bytes, PULONG got)
{
    KEY_VALUE_PARTIAL_INFORMATION *value = out;

    UNREFERENCED_PARAMETER(key);
    CHECK(class == KeyValuePartialInformation && name->Length == 16);
    CHECK(bytes >= FIELD_OFFSET(KEY_VALUE_PARTIAL_INFORMATION, Data) + 4);
    value->Type = REG_DWORD;
    value->DataLength = 4;
    RtlCopyMemory(value->Data, &test_hang, 4);
    *got = bytes;
    return STATUS_SUCCESS;
}

/* ---- Registration ---- */

static DRIVER_INITIALIZATION_DATA ddi;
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

static const struct {
    const char *name;
    void *function;
} exports[] = {
    {"DbgPrintEx", dbg_print},
    {"ExAllocatePoolWithTag", pool_alloc},
    {"ExFreePoolWithTag", pool_free},
    {"IoBuildDeviceIoControlRequest", build_ioctl},
    {"IoGetDeviceObjectPointer", device_pointer},
    {"IofCallDriver", call_driver},
    {"KeClearEvent", clear_event},
    {"KeGetCurrentThread", current_thread},
    {"KeInitializeEvent", init_event},
    {"KeSetEvent", set_event},
    {"KeSetPriorityThread", set_priority},
    {"KeStallExecutionProcessor", stall},
    {"KeWaitForSingleObject", wait_object},
    {"KfAcquireSpinLock", spin_acquire},
    {"KfReleaseSpinLock", spin_release},
    {"MmAllocateMappingAddress", map_reserve},
    {"MmFreeMappingAddress", map_free},
    {"MmGetPhysicalAddress", physical},
    {"MmMapLockedPagesWithReservedMapping", map_pages},
    {"MmUnmapReservedMapping", unmap_pages},
    {"ObReferenceObjectByHandle", reference},
    {"ObfDereferenceObject", dereference},
    {"PsCreateSystemThread", create_thread},
    {"PsTerminateSystemThread", exit_thread},
    {"READ_REGISTER_ULONG", read_register},
    {"WRITE_REGISTER_ULONG", write_register},
    {"ZwClose", close},
    {"ZwLoadDriver", load_driver},
    {"ZwOpenKey", open_key},
    {"ZwQueryValueKey", query_value},
    {"_except_handler3", unexpected},
    {"memcpy", memcpy},
    {"memset", memset},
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

static HANDLE adapter;
static struct {
    CM_RESOURCE_LIST list;
    CM_PARTIAL_RESOURCE_DESCRIPTOR more[4];
} resources;
static DXGKARGCB_NOTIFY_INTERRUPT_DATA events[4096];
static volatile LONG event_count;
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
static NTSTATUS APIENTRY cb_config(HANDLE handle, ULONG type, PVOID buffer, ULONG offset,
                                   ULONG length, PULONG got)
{
    UNREFERENCED_PARAMETER(handle);
    CHECK(type == DXGK_WHICHSPACE_CONFIG && offset == 0x5c && length == 4);
    *(ULONG *)buffer = STOLEN_PA;
    *got = 4;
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
    events[event_count % ARRAYSIZE(events)] = *data;
    InterlockedIncrement(&event_count);
    SetEvent(event_signal);
}
static BOOLEAN APIENTRY cb_dpc(HANDLE handle)
{
    UNREFERENCED_PARAMETER(handle);
    return TRUE;
}
static void *APIENTRY cb_handle_data(const DXGKARGCB_GETHANDLEDATA *args)
{
    return (void *)args->hObject; /* the test's handles are the driver's */
}

static const DXGKARGCB_NOTIFY_INTERRUPT_DATA *next_event(LONG after)
{
    while (event_count <= after)
        if (WaitForSingleObject(event_signal, 10000)) {
            printf("no event %ld\n", after);
            exit(1);
        }
    return &events[after];
}

/* ---- A VidPN of one path ---- */

struct mode_set {
    ULONG count, pinned; /* pinned: mode number, from 1 */
    D3DKMDT_VIDPN_SOURCE_MODE source[4];
    D3DKMDT_VIDPN_TARGET_MODE target[4];
};
static struct vidpn {
    ULONG paths;
    D3DKMDT_VIDPN_PRESENT_PATH path;
    struct mode_set *source, *target;
} vidpn;
static LONG acquired;

static NTSTATUS APIENTRY topology_count(const D3DKMDT_HVIDPNTOPOLOGY t, SIZE_T *n)
{
    UNREFERENCED_PARAMETER(t);
    *n = vidpn.paths;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY topology_first(const D3DKMDT_HVIDPNTOPOLOGY t,
                                        const D3DKMDT_VIDPN_PRESENT_PATH **path)
{
    UNREFERENCED_PARAMETER(t);
    acquired++;
    *path = &vidpn.path;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY topology_release(const D3DKMDT_HVIDPNTOPOLOGY t,
                                          const D3DKMDT_VIDPN_PRESENT_PATH *const path)
{
    UNREFERENCED_PARAMETER(t);
    CHECK(path == &vidpn.path);
    acquired--;
    return STATUS_SUCCESS;
}
static NTSTATUS APIENTRY topology_support(const D3DKMDT_HVIDPNTOPOLOGY t,
                                          const D3DKMDT_VIDPN_PRESENT_PATH *const path)
{
    UNREFERENCED_PARAMETER(t);
    vidpn.path.ContentTransformation = path->ContentTransformation;
    return STATUS_SUCCESS;
}
static const DXGK_VIDPNTOPOLOGY_INTERFACE topology_api = {
    .pfnGetNumPaths = topology_count,
    .pfnAcquireFirstPathInfo = topology_first,
    .pfnReleasePathInfo = topology_release,
    .pfnUpdatePathSupportInfo = topology_support,
};

/* The source and target mode sets differ in types alone. */
#define MODE_SET(kind, KIND)                                                                       \
    static NTSTATUS APIENTRY kind##_pinned(const D3DKMDT_HVIDPN##KIND##MODESET s,                  \
                                           const D3DKMDT_VIDPN_##KIND##_MODE **mode)               \
    {                                                                                              \
        struct mode_set *set = (void *)s;                                                          \
        *mode = set->pinned ? &set->kind[set->pinned - 1] : NULL;                                  \
        acquired += !!set->pinned;                                                                 \
        return set->pinned ? STATUS_SUCCESS : STATUS_GRAPHICS_MODE_NOT_PINNED;                     \
    }                                                                                              \
    static NTSTATUS APIENTRY kind##_release(const D3DKMDT_HVIDPN##KIND##MODESET s,                 \
                                            const D3DKMDT_VIDPN_##KIND##_MODE *const mode)         \
    {                                                                                              \
        (void)s;                                                                                   \
        CHECK(!!mode);                                                                             \
        acquired--;                                                                                \
        return STATUS_SUCCESS;                                                                     \
    }                                                                                              \
    static NTSTATUS APIENTRY kind##_new(const D3DKMDT_HVIDPN##KIND##MODESET s,                     \
                                        D3DKMDT_VIDPN_##KIND##_MODE **mode)                        \
    {                                                                                              \
        struct mode_set *set = (void *)s;                                                          \
        *mode = &set->kind[set->count];                                                            \
        acquired++;                                                                                \
        return STATUS_SUCCESS;                                                                     \
    }                                                                                              \
    static NTSTATUS APIENTRY kind##_add(D3DKMDT_HVIDPN##KIND##MODESET s,                           \
                                        D3DKMDT_VIDPN_##KIND##_MODE *const mode)                   \
    {                                                                                              \
        struct mode_set *set = (void *)s;                                                          \
        CHECK(mode == &set->kind[set->count]);                                                     \
        set->count++;                                                                              \
        acquired--;                                                                                \
        return STATUS_SUCCESS;                                                                     \
    }                                                                                              \
    static const DXGK_VIDPN##KIND##MODESET_INTERFACE kind##_api = {                                \
        .pfnAcquirePinnedModeInfo = kind##_pinned,                                                 \
        .pfnReleaseModeInfo = kind##_release,                                                      \
        .pfnCreateNewModeInfo = kind##_new,                                                        \
        .pfnAddMode = kind##_add,                                                                  \
    };                                                                                             \
    static NTSTATUS APIENTRY kind##_set_acquire(const D3DKMDT_HVIDPN v, const UINT id,             \
                                                D3DKMDT_HVIDPN##KIND##MODESET *set,                \
                                                const DXGK_VIDPN##KIND##MODESET_INTERFACE **api)   \
    {                                                                                              \
        (void)v;                                                                                   \
        CHECK(!id);                                                                                \
        *set = (void *)vidpn.kind;                                                                 \
        *api = &kind##_api;                                                                        \
        acquired += !!vidpn.kind;                                                                  \
        return STATUS_SUCCESS;                                                                     \
    }                                                                                              \
    static NTSTATUS APIENTRY kind##_set_release(const D3DKMDT_HVIDPN v,                            \
                                                const D3DKMDT_HVIDPN##KIND##MODESET set)           \
    {                                                                                              \
        (void)v;                                                                                   \
        CHECK(!!set);                                                                              \
        acquired--;                                                                                \
        return STATUS_SUCCESS;                                                                     \
    }                                                                                              \
    static NTSTATUS APIENTRY kind##_set_new(const D3DKMDT_HVIDPN v, const UINT id,                 \
                                            D3DKMDT_HVIDPN##KIND##MODESET *set,                    \
                                            const DXGK_VIDPN##KIND##MODESET_INTERFACE **api)       \
    {                                                                                              \
        (void)v;                                                                                   \
        CHECK(!id);                                                                                \
        *set = calloc(1, sizeof(struct mode_set));                                                 \
        *api = &kind##_api;                                                                        \
        acquired++;                                                                                \
        return STATUS_SUCCESS;                                                                     \
    }                                                                                              \
    static NTSTATUS APIENTRY kind##_set_assign(D3DKMDT_HVIDPN v, const UINT id,                    \
                                               const D3DKMDT_HVIDPN##KIND##MODESET set)            \
    {                                                                                              \
        (void)v;                                                                                   \
        CHECK(!id);                                                                                \
        vidpn.kind = (void *)set;                                                                  \
        acquired--;                                                                                \
        return STATUS_SUCCESS;                                                                     \
    }
MODE_SET(source, SOURCE)
MODE_SET(target, TARGET)

static NTSTATUS APIENTRY vidpn_topology(const D3DKMDT_HVIDPN v, D3DKMDT_HVIDPNTOPOLOGY *t,
                                        const DXGK_VIDPNTOPOLOGY_INTERFACE **api)
{
    UNREFERENCED_PARAMETER(v);
    *t = (void *)&vidpn;
    *api = &topology_api;
    return STATUS_SUCCESS;
}
static const DXGK_VIDPN_INTERFACE vidpn_api = {
    .pfnGetTopology = vidpn_topology,
    .pfnAcquireSourceModeSet = source_set_acquire,
    .pfnReleaseSourceModeSet = source_set_release,
    .pfnCreateNewSourceModeSet = source_set_new,
    .pfnAssignSourceModeSet = source_set_assign,
    .pfnAcquireTargetModeSet = target_set_acquire,
    .pfnReleaseTargetModeSet = target_set_release,
    .pfnCreateNewTargetModeSet = target_set_new,
    .pfnAssignTargetModeSet = target_set_assign,
};
static NTSTATUS APIENTRY cb_vidpn(const D3DKMDT_HVIDPN v,
                                  const DXGK_VIDPN_INTERFACE_VERSION version,
                                  const DXGK_VIDPN_INTERFACE **api)
{
    CHECK(v == (void *)&vidpn && version == DXGK_VIDPN_INTERFACE_VERSION_V1);
    *api = &vidpn_api;
    return STATUS_SUCCESS;
}

/* ---- Tests ---- */

static void start(void)
{
    static DXGKRNL_INTERFACE dxgk = {
        .Size = sizeof(dxgk),
        .DxgkCbGetDeviceInformation = cb_device_information,
        .DxgkCbMapMemory = cb_map,
        .DxgkCbUnmapMemory = cb_unmap,
        .DxgkCbReadDeviceSpace = cb_config,
        .DxgkCbSynchronizeExecution = cb_synchronize,
        .DxgkCbNotifyInterrupt = cb_interrupt,
        .DxgkCbQueueDpc = cb_dpc,
        .DxgkCbGetHandleData = cb_handle_data,
        .DxgkCbQueryVidPnInterface = cb_vidpn,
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
    CHECK(ddi.DxgkDdiStartDevice(adapter, &info, &dxgk, &sources, &children) == STATUS_SUCCESS);
    CHECK(sources == 1 && children == 1);
}

static void test_start(void)
{
    DXGK_CHILD_DESCRIPTOR child[2] = {0};
    DXGK_DRIVERCAPS caps;
    struct pbwddm_adapter a;
    DXGK_SEGMENTDESCRIPTOR segment;
    DXGK_QUERYSEGMENTOUT query = {0};
    DXGKARG_QUERYADAPTERINFO args = {DXGKQAITYPE_DRIVERCAPS, NULL, 0, &caps, sizeof(caps)};

    firmware();
    start();
    CHECK(gtt[0] == (STOLEN_PA | 9));
    CHECK(gtt[2047] == (PFN0 << PAGE_SHIFT | 9) && gtt[65535] == gtt[2047]); /* scratch */
    CHECK(regs[0x6101c / 4] == ((W - 1) << 16 | (H - 1)) && !regs[0x61230 / 4]);
    CHECK((regs[0x71008 / 4] & 0x80000000) && !(regs[0x71180 / 4] & 0x80000000));
    CHECK(regs[0x71400 / 4] == 0x80000000 && !regs[0x20a0 / 4]);
    CHECK(ddi.DxgkDdiQueryChildRelations(adapter, child, sizeof(child)) == STATUS_SUCCESS);
    CHECK(child[0].ChildDeviceType == TypeVideoOutput && !child[1].ChildDeviceType);
    CHECK(ddi.DxgkDdiQueryAdapterInfo(adapter, &args) == STATUS_SUCCESS);
    CHECK(caps.GpuEngineTopology.NbAsymetricProcessingNodes == 1);
    args.Type = DXGKQAITYPE_UMDRIVERPRIVATE;
    args.pOutputData = &a;
    args.OutputDataSize = sizeof(a);
    CHECK(ddi.DxgkDdiQueryAdapterInfo(adapter, &args) == STATUS_SUCCESS);
    CHECK(a.magic == PBWDDM_MAGIC && a.version == PBWDDM_VERSION && !a.flags);
    args.Type = DXGKQAITYPE_QUERYSEGMENT;
    args.pOutputData = &query;
    args.OutputDataSize = sizeof(query);
    CHECK(ddi.DxgkDdiQueryAdapterInfo(adapter, &args) == STATUS_SUCCESS && query.NbSegment == 1);
    query.pSegmentDescriptor = &segment;
    CHECK(ddi.DxgkDdiQueryAdapterInfo(adapter, &args) == STATUS_SUCCESS);
    CHECK(segment.BaseAddress.LowPart == 8 << 20 && segment.Size == 248 << 20);
    CHECK(segment.CpuTranslatedAddress.LowPart == APERTURE_PA + (8 << 20));
}

static void enumerate(D3DKMDT_ENUMCOFUNCMODALITY_PIVOT_TYPE pivot)
{
    DXGKARG_ENUMVIDPNCOFUNCMODALITY args = {.hConstrainingVidPn = (void *)&vidpn,
                                            .EnumPivotType = pivot};

    CHECK(ddi.DxgkDdiEnumVidPnCofuncModality(adapter, &args) == STATUS_SUCCESS && !acquired);
}

static BOOLEAN supported(void)
{
    DXGKARG_ISSUPPORTEDVIDPN args = {.hDesiredVidPn = (void *)&vidpn};

    CHECK(ddi.DxgkDdiIsSupportedVidPn(adapter, &args) == STATUS_SUCCESS && !acquired);
    return args.IsVidPnSupported;
}

static void test_modes(void)
{
    DXGKARG_COMMITVIDPN commit = {.hFunctionalVidPn = (void *)&vidpn};
    struct mode_set *kept;

    vidpn.paths = 0;
    CHECK(supported());
    vidpn.paths = 2;
    CHECK(!supported());
    vidpn.paths = 1;
    vidpn.path.ContentTransformation.Scaling = D3DKMDT_VPPS_UNPINNED;
    vidpn.path.ContentTransformation.Rotation = D3DKMDT_VPPR_UNPINNED;
    CHECK(supported());
    enumerate(D3DKMDT_EPT_NOPIVOT);
    CHECK(vidpn.source->count == 2 && vidpn.target->count == 1);
    CHECK(vidpn.source->source[0].Format.Graphics.PrimSurfSize.cx == W);
    CHECK(vidpn.source->source[0].Format.Graphics.Stride == W * 4);
    CHECK(vidpn.target->target[0].VideoSignalInfo.ActiveSize.cy == H);
    CHECK(vidpn.path.ContentTransformation.ScalingSupport.Identity);
    CHECK(vidpn.path.ContentTransformation.RotationSupport.Identity);
    /* A pinned set and the pivot's set stay as they are. */
    kept = vidpn.source;
    kept->pinned = 1;
    enumerate(D3DKMDT_EPT_NOPIVOT);
    CHECK(vidpn.source == kept && supported());
    kept->pinned = 0;
    enumerate(D3DKMDT_EPT_VIDPNSOURCE);
    CHECK(vidpn.source == kept);
    kept->pinned = 1;
    vidpn.target->pinned = 1;
    vidpn.path.ContentTransformation.Scaling = D3DKMDT_VPPS_IDENTITY;
    CHECK(supported() && ddi.DxgkDdiCommitVidPn(adapter, &commit) == STATUS_SUCCESS && !acquired);
    kept->source[0].Format.Graphics.PrimSurfSize.cx = 1024;
    CHECK(!supported());
    CHECK(!NT_SUCCESS(ddi.DxgkDdiCommitVidPn(adapter, &commit)));
    kept->source[0].Format.Graphics.PrimSurfSize.cx = W;
}

/* Buffers as dxgkrnl keeps them for one submission. */
static UCHAR dma[PB_DMA_BYTES], private[PB_PRIVATE_BYTES];
static ULONG fence;

/* Submits what a DDI wrote up to END and waits for its fence. */
static void submit(const void *end)
{
    DXGKARG_SUBMITCOMMAND args = {.pDmaBufferPrivateData = private,
                                  .DmaBufferPrivateDataSubmissionEndOffset = (UCHAR *)end - private,
                                  .SubmissionFenceId = ++fence};
    LONG at = event_count;

    CHECK(ddi.DxgkDdiSubmitCommand(adapter, &args) == STATUS_SUCCESS);
    CHECK(next_event(at)->InterruptType == DXGK_INTERRUPT_DMA_COMPLETED);
    CHECK(events[at].DmaCompleted.SubmissionFenceId == fence);
}

static void test_render(void)
{
    struct pbwddm_command command = {PBWDDM_MAGIC, PBWDDM_VERSION, PBWDDM_COMMAND_NONE,
                                     sizeof(command)};
    DXGKARG_RENDER args = {.pCommand = &command,
                           .CommandLength = sizeof(command),
                           .pDmaBuffer = dma,
                           .DmaSize = sizeof(dma),
                           .pDmaBufferPrivateData = private,
                           .DmaBufferPrivateDataSize = sizeof(private)};

    CHECK(ddi.DxgkDdiRender(NULL, &args) == STATUS_SUCCESS && args.pDmaBuffer != dma);
    submit(args.pDmaBufferPrivateData);
    command.op = 77;
    CHECK(ddi.DxgkDdiRender(NULL, &args) == STATUS_INVALID_USER_BUFFER);
    args.CommandLength = 4;
    CHECK(ddi.DxgkDdiRender(NULL, &args) == STATUS_INVALID_USER_BUFFER);
}

struct surface {
    HANDLE handle;
    ULONG first, pages, pitch; /* first: page of the segment, and of memory after PFN0 */
};

/* A page of the segment shows the page frame that mirrors it, so that runs are not contiguous. */
static ULONG backing(const struct surface *s, ULONG i)
{
    return PFN0 + 1 + s->first + (s->pages - 1 - i);
}

static void aperture(const struct surface *s, BOOLEAN map)
{
    static struct {
        MDL mdl;
        PFN_NUMBER pfn[4096];
    } list;
    DXGKARG_BUILDPAGINGBUFFER args = {0};
    ULONG passes = 0;
    NTSTATUS status;

    for (ULONG i = 0; i < s->pages; i++)
        list.pfn[i + 3] = backing(s, i);
    if (map) {
        args.Operation = DXGK_OPERATION_MAP_APERTURE_SEGMENT;
        args.MapApertureSegment.SegmentId = 1;
        args.MapApertureSegment.OffsetInPages = s->first;
        args.MapApertureSegment.NumberOfPages = s->pages;
        args.MapApertureSegment.pMdl = &list.mdl;
        args.MapApertureSegment.MdlOffset = 3;
    } else {
        args.Operation = DXGK_OPERATION_UNMAP_APERTURE_SEGMENT;
        args.UnmapApertureSegment.SegmentId = 1;
        args.UnmapApertureSegment.OffsetInPages = s->first;
        args.UnmapApertureSegment.NumberOfPages = s->pages;
    }
    do {
        args.pDmaBuffer = dma;
        args.DmaSize = sizeof(dma);
        args.pDmaBufferPrivateData = private;
        args.DmaBufferPrivateDataSize = 2048; /* less than one surface needs */
        status = ddi.DxgkDdiBuildPagingBuffer(adapter, &args);
        CHECK(args.pDmaBuffer != dma);
        submit(args.pDmaBufferPrivateData);
        passes++;
    } while (status == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER && passes < 100);
    CHECK(status == STATUS_SUCCESS && (passes > 1) == (map && s->pages > 510));
    for (ULONG i = 0; i < s->pages; i++)
        CHECK(gtt[2048 + s->first + i] == ((map ? backing(s, i) : PFN0) << PAGE_SHIFT | 9));
}

static struct surface make(D3DKMDT_STANDARDALLOCATION_TYPE type, ULONG w, ULONG h, ULONG first)
{
    D3DKMDT_SHAREDPRIMARYSURFACEDATA primary = {w, h, D3DDDIFMT_A8R8G8B8, {60, 1}, 0};
    D3DKMDT_SHADOWSURFACEDATA shadow = {w, h, D3DDDIFMT_X8R8G8B8, 0};
    struct pbwddm_allocation desc;
    DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA get = {.StandardAllocationType = type};
    DXGK_ALLOCATIONINFO info = {0};
    DXGKARG_CREATEALLOCATION create = {.NumAllocations = 1, .pAllocationInfo = &info};

    if (type == D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE)
        get.pCreateSharedPrimarySurfaceData = &primary;
    else
        get.pCreateShadowSurfaceData = &shadow;
    CHECK(ddi.DxgkDdiGetStandardAllocationDriverData(adapter, &get) == STATUS_SUCCESS);
    CHECK(get.AllocationPrivateDriverDataSize == sizeof(desc));
    get.pAllocationPrivateDriverData = &desc;
    CHECK(ddi.DxgkDdiGetStandardAllocationDriverData(adapter, &get) == STATUS_SUCCESS);
    info.pPrivateDriverData = &desc;
    info.PrivateDriverDataSize = sizeof(desc);
    CHECK(ddi.DxgkDdiCreateAllocation(adapter, &create) == STATUS_SUCCESS);
    CHECK(info.Flags.CpuVisible && info.Size == desc.size);
    CHECK(info.Flags.Cached == (type != D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE));
    return (struct surface){info.hAllocation, first, desc.size >> PAGE_SHIFT, desc.pitch};
}

static ULONG *pixel(const struct surface *s, LONG x, LONG y)
{
    ULONG at = y * s->pitch + x * 4;

    return (ULONG *)(page(backing(s, at >> PAGE_SHIFT)) + (at & (PAGE_SIZE - 1)));
}

static ULONG colour(LONG x, LONG y)
{
    return (y * 4099 + x) * 2654435761u;
}

static void place(DXGK_ALLOCATIONLIST *entry, const struct surface *s)
{
    entry->SegmentId = s ? 1 : 0;
    entry->PhysicalAddress.LowPart = s ? (2048 + s->first) << PAGE_SHIFT : 0;
}

/* Every second call knows the addresses before the present, and then Windows does not patch. */
static NTSTATUS present(const struct surface *dst, const struct surface *src, RECT to, RECT from,
                        const RECT *rects, ULONG count, ULONG *passes)
{
    DXGK_ALLOCATIONLIST list[3] = {0};
    D3DDDI_PATCHLOCATIONLIST patches[4];
    DXGKARG_PRESENT args = {.pAllocationList = list,
                            .DstRect = to,
                            .SrcRect = from,
                            .SubRectCnt = count,
                            .pDstSubRects = rects,
                            .Color = 0x00c0ffee};
    static ULONG calls;
    BOOLEAN known = calls++ & 1;
    NTSTATUS status;

    args.Flags.Blt = !!src;
    args.Flags.ColorFill = !src;
    list[DXGK_PRESENT_DESTINATION_INDEX].hDeviceSpecificAllocation = dst->handle;
    list[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation = src ? src->handle : NULL;
    *passes = 0;
    do {
        DXGKARG_PATCH patch = {.pDmaBufferPrivateData = private,
                               .pAllocationList = list,
                               .AllocationListSize = 3,
                               .pPatchLocationList = patches};

        place(&list[DXGK_PRESENT_DESTINATION_INDEX], known ? dst : NULL);
        place(&list[DXGK_PRESENT_SOURCE_INDEX], known ? src : NULL);
        args.pDmaBuffer = dma;
        args.DmaSize = sizeof(dma);
        args.pDmaBufferPrivateData = private;
        args.DmaBufferPrivateDataSize = sizeof(private);
        args.pPatchLocationListOut = patches;
        args.PatchLocationListOutSize = ARRAYSIZE(patches);
        status = ddi.DxgkDdiPresent(NULL, &args);
        if (!NT_SUCCESS(status) && status != STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER)
            return status;
        place(&list[DXGK_PRESENT_DESTINATION_INDEX], dst);
        place(&list[DXGK_PRESENT_SOURCE_INDEX], src);
        patch.DmaBufferPrivateDataSubmissionEndOffset =
            (UCHAR *)args.pDmaBufferPrivateData - private;
        patch.PatchLocationListSubmissionLength = args.pPatchLocationListOut - patches;
        if (!known)
            CHECK(ddi.DxgkDdiPatch(adapter, &patch) == STATUS_SUCCESS);
        submit(args.pDmaBufferPrivateData);
    } while (++*passes < 100 && status == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);
    return status;
}

static struct surface screen, shadow;

static void test_present(void)
{
    static RECT many[2000];
    RECT all = {0, 0, W, H}, to = {-20, 700, 80, 800}, from = {100, 50, 200, 150};
    ULONG passes, bad = 0;

    screen = make(D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE, W, H, 64);
    shadow = make(D3DKMDT_STANDARDALLOCATION_SHADOWSURFACE, W, H, 2000);
    aperture(&screen, TRUE);
    aperture(&shadow, TRUE);
    for (LONG y = 0; y < H; y++)
        for (LONG x = 0; x < W; x++)
            *pixel(&shadow, x, y) = colour(x, y);
    CHECK(present(&screen, &shadow, all, all, NULL, 0, &passes) == STATUS_SUCCESS && passes == 1);
    for (LONG y = 0; y < H; y++)
        for (LONG x = 0; x < W; x++)
            bad += *pixel(&screen, x, y) != colour(x, y);
    CHECK(!bad);
    /* A fill in many rectangles takes several buffers. */
    for (LONG i = 0; i < 2000; i++)
        many[i] = (RECT){i % 50 * 32, i / 50 * 19, i % 50 * 32 + 16, i / 50 * 19 + 10};
    CHECK(present(&screen, NULL, all, all, many, 2000, &passes) == STATUS_SUCCESS && passes == 2);
    for (LONG y = 0; y < H; y++)
        for (LONG x = 0; x < W; x++)
            bad += *pixel(&screen, x, y) !=
                   (x % 32 < 16 && y % 19 < 10 && y / 19 < 40 ? 0x00c0ffee : colour(x, y));
    CHECK(!bad);
    /* Partly off the screen, then scaled up by two. */
    CHECK(present(&screen, &shadow, to, from, NULL, 0, &passes) == STATUS_SUCCESS);
    CHECK(*pixel(&screen, 0, 700) == colour(120, 50));
    CHECK(*pixel(&screen, 79, 767) == colour(199, 117));
    to = (RECT){200, 100, 400, 300};
    CHECK(present(&screen, &shadow, to, from, NULL, 0, &passes) == STATUS_SUCCESS);
    for (LONG y = 0; y < 200; y++)
        for (LONG x = 0; x < 200; x++)
            bad += *pixel(&screen, 200 + x, 100 + y) != colour(100 + x / 2, 50 + y / 2);
    CHECK(!bad && !windows_mapped);
    from.right = W + 1;
    CHECK(!NT_SUCCESS(present(&screen, &shadow, to, from, NULL, 0, &passes)));
}

static void test_refusals(void)
{
    struct pbwddm_allocation good = {.magic = PBWDDM_MAGIC,
                                     .version = PBWDDM_VERSION,
                                     .kind = PBWDDM_ALLOCATION_SURFACE,
                                     .format = D3DDDIFMT_A8R8G8B8,
                                     .width = 100,
                                     .height = 100,
                                     .pitch = 512,
                                     .size = 53248},
                             bad[6];
    DXGK_ALLOCATIONINFO info[2] = {0};
    DXGKARG_CREATEALLOCATION create = {.NumAllocations = 2, .pAllocationInfo = info};
    LONG blocks = pool_blocks;

    for (ULONG i = 0; i < ARRAYSIZE(bad); i++)
        bad[i] = good;
    bad[0].version++;
    bad[1].pitch = 384;
    bad[2].size = 49152;
    bad[3].size = 0xfffff000;
    bad[4].height = 0;
    bad[5].kind = PBWDDM_ALLOCATION_PRIMARY; /* not the panel's size */
    log_quiet = 1;
    for (ULONG i = 0; i < ARRAYSIZE(bad); i++) {
        info[0].pPrivateDriverData = &good;
        info[1].pPrivateDriverData = &bad[i];
        info[0].PrivateDriverDataSize = info[1].PrivateDriverDataSize = sizeof(good);
        CHECK(!NT_SUCCESS(ddi.DxgkDdiCreateAllocation(adapter, &create)));
        CHECK(pool_blocks == blocks); /* the good one before it is freed */
    }
    log_quiet = 0;
}

static void vblank(BOOLEAN expect, ULONG address)
{
    LONG at = event_count;

    regs[0x20a4 / 4] |= 0x20;
    regs[0x71024 / 4] |= 0x206;
    CHECK(ddi.DxgkDdiInterruptRoutine(adapter, 0) == expect);
    CHECK(event_count == at + expect);
    if (expect)
        CHECK(events[at].CrtcVsync.PhysicalAddress.LowPart == address);
}

static void test_scanout(void)
{
    DXGKARG_SETVIDPNSOURCEADDRESS address = {.PrimarySegment = 1, .hAllocation = screen.handle};
    DXGKARG_SETVIDPNSOURCEVISIBILITY visible = {.Visible = TRUE};
    static ULONG shape[32 * 32];
    DXGKARG_SETPOINTERSHAPE pointer = {.Width = 32, .Height = 32, .Pitch = 128, .pPixels = shape};
    DXGKARG_SETPOINTERPOSITION position = {.X = -3, .Y = 5, .Flags.Visible = 1};

    address.PrimaryAddress.LowPart = 0x840000;
    CHECK(ddi.DxgkDdiSetVidPnSourceAddress(adapter, &address) == STATUS_SUCCESS);
    CHECK(ddi.DxgkDdiSetVidPnSourceVisibility(adapter, &visible) == STATUS_SUCCESS);
    CHECK(regs[0x71180 / 4] == 0x99000000 && regs[0x71188 / 4] == W * 4);
    CHECK(regs[0x71184 / 4] == 0x840000);
    vblank(FALSE, 0); /* not enabled */
    CHECK(ddi.DxgkDdiControlInterrupt(adapter, DXGK_INTERRUPT_CRTC_VSYNC, TRUE) == STATUS_SUCCESS);
    CHECK(!ddi.DxgkDdiInterruptRoutine(adapter, 0)); /* the old vblank is gone */
    vblank(TRUE, 0x840000);
    address.PrimaryAddress.LowPart = 0x900000;
    CHECK(ddi.DxgkDdiSetVidPnSourceAddress(adapter, &address) == STATUS_SUCCESS);
    vblank(TRUE, 0x900000);
    /* A store after a vblank that is still pending shows one frame later. */
    regs[0x20a4 / 4] |= 0x20;
    address.PrimaryAddress.LowPart = 0xa00000;
    CHECK(ddi.DxgkDdiSetVidPnSourceAddress(adapter, &address) == STATUS_SUCCESS);
    vblank(TRUE, 0x900000);
    vblank(TRUE, 0xa00000);

    shape[33] = 0x80402010;
    pointer.Flags.Color = 1;
    CHECK(ddi.DxgkDdiSetPointerShape(adapter, &pointer) == STATUS_SUCCESS);
    CHECK(cursor[65] == 0x80402010 && !cursor[33]);
    CHECK(ddi.DxgkDdiSetPointerPosition(adapter, &position) == STATUS_SUCCESS);
    CHECK(regs[0x700c0 / 4] == 0x10000027 && regs[0x700c8 / 4] == 0x00058003);
    CHECK(regs[0x700c4 / 4] > STOLEN_PA && regs[0x700c4 / 4] < STOLEN_PA + (8 << 20));
}

static void test_timeout(void)
{
    DXGKARG_SUBMITCOMMAND args = {.Flags.NullRendering = 1};
    DXGKARG_PREEMPTCOMMAND preempt = {.PreemptionFenceId = 700};
    LONG at = event_count;

    CHECK(ddi.DxgkDdiPreemptCommand(adapter, &preempt) == STATUS_SUCCESS);
    CHECK(next_event(at)->InterruptType == DXGK_INTERRUPT_DMA_PREEMPTED);
    CHECK(events[at].DmaPreempted.PreemptionFenceId == 700);
    CHECK(events[at].DmaPreempted.LastCompletedFenceId == fence);

    CHECK(ddi.DxgkDdiStopDevice(adapter) == STATUS_SUCCESS);
    CHECK(regs[0x6101c / 4] == (639 << 16 | 479) && regs[0x61230 / 4] == 0x80000000);
    CHECK(!regs[0x71400 / 4] && (regs[0x71008 / 4] & 0x80000000));
    test_hang = 2;
    start();
    at = event_count;
    for (args.SubmissionFenceId = 800; args.SubmissionFenceId < 804; args.SubmissionFenceId++)
        CHECK(ddi.DxgkDdiSubmitCommand(adapter, &args) == STATUS_SUCCESS);
    CHECK(next_event(at)->DmaCompleted.SubmissionFenceId == 800);
    Sleep(100);
    CHECK(event_count == at + 1);
    CHECK(ddi.DxgkDdiResetFromTimeout(adapter) == STATUS_SUCCESS);
    CHECK(ddi.DxgkDdiRestartFromTimeout(adapter) == STATUS_SUCCESS);
    CHECK(ddi.DxgkDdiSubmitCommand(adapter, &args) == STATUS_SUCCESS);
    CHECK(next_event(at + 1)->DmaCompleted.SubmissionFenceId == 804);
    CHECK(event_count == at + 2);
}

int __cdecl main(int argc, char **argv)
{
    DRIVER_INITIALIZE *entry;
    HANDLE handles[2];
    DXGKARG_DESTROYALLOCATION destroy = {.NumAllocations = 2, .pAllocationList = handles};

    if (argc != 2)
        return 2;
    memory = VirtualAlloc(NULL, PAGES << PAGE_SHIFT, 0x3000, 4);
    event_signal = CreateEventA(NULL, FALSE, FALSE, NULL);
    entry = load(argv[1]);
    CHECK(entry(NULL, NULL) == STATUS_SUCCESS && ddi.Version == DXGKDDI_INTERFACE_VERSION_WIN7);
    CHECK(ddi.DxgkDdiAddDevice(NULL, &adapter) == STATUS_SUCCESS);
    test_start();
    test_modes();
    test_render();
    test_present();
    test_refusals();
    test_scanout();
    aperture(&shadow, FALSE);
    test_timeout();
    handles[0] = screen.handle;
    handles[1] = shadow.handle;
    CHECK(ddi.DxgkDdiDestroyAllocation(adapter, &destroy) == STATUS_SUCCESS);
    CHECK(ddi.DxgkDdiStopDevice(adapter) == STATUS_SUCCESS);
    CHECK(ddi.DxgkDdiRemoveDevice(adapter) == STATUS_SUCCESS);
    CHECK(pool_blocks == 2); /* the scratch pages of two starts */
    printf("%d of %d checks failed\n", failures, checks);
    return !!failures;
}
