/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* Entry, device start and stop, capabilities, and the calls that need no file of their own. */
#include <initguid.h>
#include "miniport.h"
#include <stdarg.h>
#include <stdio.h>
#include "../update-agent/windows/armed.h"

/* Read once per load from the service's registry key. A driver without the permission leaves the
 * hardware alone and Windows on VGA. The SGX has its own: without it the picture stays. */
static BOOLEAN armed, sgx_allowed, video_allowed;

/* ---- Log ---- */

#define LOG_LINES 48u
#define LOG_LINE 160u
static char log_lines[LOG_LINES][LOG_LINE];
static volatile LONG log_count;
static WCHAR service_path[256];

/* Inline, clang 18 drops the store of an argument. */
__declspec(noinline) void __cdecl pb_log(const char *format, ...)
{
    va_list args;

    va_start(args, format);
    /* Severity "error" is the one Windows prints without a debug filter. */
    vDbgPrintExWithPrefix("poulsback: ", DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL, format, args);
    if (KeGetCurrentIrql() <= DISPATCH_LEVEL) {
        ULONG at = (ULONG)InterlockedIncrement(&log_count) - 1;

        /* The first lines tell of the start, so a full log drops the new ones. */
        if (at < LOG_LINES)
            _vsnprintf(log_lines[at], LOG_LINE - 1, format, args);
    }
    va_end(args);
}

/* As REG_MULTI_SZ, a line in each string. */
void pb_log_save(void)
{
    ULONG lines = min((ULONG)log_count, LOG_LINES), n = 0;
    ULONG bytes = (lines * LOG_LINE + 1) * sizeof(WCHAR);
    WCHAR *text = ExAllocatePoolWithTag(PagedPool, bytes, PB_TAG);
    UNICODE_STRING path, name = RTL_CONSTANT_STRING(L"Log");
    OBJECT_ATTRIBUTES attributes;
    HANDLE key;

    if (!text)
        return;
    for (ULONG i = 0; i < lines; i++) {
        for (const char *c = log_lines[i]; *c && *c != '\n'; c++)
            text[n++] = (WCHAR)*c;
        if (log_lines[i][0]) /* an empty string would end the list */
            text[n++] = 0;
    }
    text[n++] = 0;
    RtlInitUnicodeString(&path, service_path);
    InitializeObjectAttributes(&attributes, &path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL,
                               NULL);
    if (NT_SUCCESS(ZwOpenKey(&key, KEY_SET_VALUE, &attributes))) {
        ZwSetValueKey(key, &name, 0, REG_MULTI_SZ, text, n * sizeof(WCHAR));
        ZwFlushKey(key);
        ZwClose(key);
    }
    ExFreePoolWithTag(text, PB_TAG);
}

/* ---- Device ---- */

static NTSTATUS NTAPI add_device(const PDEVICE_OBJECT physical, PVOID *context)
{
    struct pb_adapter *pb = ExAllocatePoolWithTag(NonPagedPool, sizeof(*pb), PB_TAG);

    UNREFERENCED_PARAMETER(physical);
    if (!pb)
        return STATUS_NO_MEMORY;
    RtlZeroMemory(pb, sizeof(*pb));
    *context = pb;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI remove_device(const PVOID context)
{
    ExFreePoolWithTag(context, PB_TAG);
    return STATUS_SUCCESS;
}

/* BAR0 registers, BAR2 aperture, BAR3 GTT, in this order among the memory ranges. */
static NTSTATUS find_ranges(struct pb_adapter *pb, const CM_RESOURCE_LIST *resources)
{
    const CM_PARTIAL_RESOURCE_LIST *list;
    ULONG seen = 0;

    if (!resources || !resources->Count)
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    list = &resources->List[0].PartialResourceList;
    for (ULONG i = 0; i < list->Count; i++) {
        const CM_PARTIAL_RESOURCE_DESCRIPTOR *d = &list->PartialDescriptors[i];

        if (d->Type != CmResourceTypeMemory)
            continue;
        if (seen == 0 && d->u.Memory.Length == 512 << 10) {
            pb->mmio_pa = d->u.Memory.Start;
            seen = 1;
        } else if (seen == 1 && d->u.Memory.Length >= 64 << 20) {
            pb->aperture_pa = d->u.Memory.Start;
            pb->aperture_bytes = d->u.Memory.Length;
            seen = 2;
        } else if (seen == 2 && d->u.Memory.Length >= 64 << 10) {
            pb->gtt_pa = d->u.Memory.Start;
            pb->aperture_bytes =
                min(pb->aperture_bytes, min(d->u.Memory.Length / 4, PB_GTT_ENTRIES) << PAGE_SHIFT);
            seen = 3;
        }
    }
    return seen == 3 ? STATUS_SUCCESS : STATUS_DEVICE_CONFIGURATION_ERROR;
}

/* A DWORD of a registry key, 0 where it is missing. Only administrators write there. */
static ULONG read_setting(UNICODE_STRING *path, const WCHAR *text)
{
    UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    KEY_VALUE_PARTIAL_INFORMATION *value = (void *)buffer;
    OBJECT_ATTRIBUTES attributes;
    UNICODE_STRING name;
    HANDLE key;
    ULONG got, setting = 0;

    RtlInitUnicodeString(&name, text);
    InitializeObjectAttributes(&attributes, path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL,
                               NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_READ, &attributes)))
        return 0;
    if (NT_SUCCESS(
            ZwQueryValueKey(key, &name, KeyValuePartialInformation, value, sizeof(buffer), &got)) &&
        value->Type == REG_DWORD && value->DataLength == sizeof(ULONG))
        RtlCopyMemory(&setting, value->Data, sizeof(ULONG));
    ZwClose(key);
    return setting;
}

/* The SGX's permission. A machine that dies with the SGX in doubt must come up with the picture
 * alone. A trial's permission is a 0 by now: no recovery makes it more, but a loss deletes it, and
 * then keep.cmd gives none. */
void pb_sgx_permit(enum pb_sgx_permit permit)
{
    static BOOLEAN doubted;
    static const ULONG values[] = {[PB_SGX_DOUBT] = 0, [PB_SGX_AGAIN] = 2};
    UNICODE_STRING path, name = RTL_CONSTANT_STRING(L"Sgx");
    OBJECT_ATTRIBUTES attributes;
    HANDLE key;

    RtlInitUnicodeString(&path, service_path);
    if (permit == PB_SGX_DOUBT)
        doubted = read_setting(&path, L"Sgx") == 2;
    if (permit != PB_SGX_NEVER && !doubted)
        return;
    if (permit != PB_SGX_DOUBT)
        doubted = FALSE;
    InitializeObjectAttributes(&attributes, &path, OBJ_KERNEL_HANDLE | OBJ_CASE_INSENSITIVE, NULL,
                               NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_SET_VALUE, &attributes)))
        return;
    if (permit == PB_SGX_NEVER)
        ZwDeleteValueKey(key, &name);
    else
        ZwSetValueKey(key, &name, 0, REG_DWORD, (void *)&values[permit], sizeof(ULONG));
    ZwFlushKey(key);
    ZwClose(key);
}

static NTSTATUS NTAPI stop_device(const PVOID context)
{
    struct pb_adapter *pb = context;
    HANDLE handle = pb->dxgk.DeviceHandle;

    pb_engine_stop(pb);
    pb_sgx_stop(pb);
    pb_display_stop(pb);
    if (pb->cursor)
        pb->dxgk.DxgkCbUnmapMemory(handle, pb->cursor);
    if (pb->gtt)
        pb->dxgk.DxgkCbUnmapMemory(handle, (void *)pb->gtt);
    if (pb->mmio)
        pb->dxgk.DxgkCbUnmapMemory(handle, (void *)pb->mmio);
    if (pb->pfn)
        ExFreePoolWithTag(pb->pfn, PB_TAG);
    /* The GTT keeps naming the scratch page, so it outlives the device: nothing reads it, and a
     * restart allocates another. */
    RtlZeroMemory(pb, sizeof(*pb));
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI start_device(const PVOID context, PDXGK_START_INFO start,
                                   PDXGKRNL_INTERFACE dxgk, PULONG sources, PULONG children)
{
    struct pb_adapter *pb = context;
    DXGK_DEVICE_INFO info = {0};
    void *va;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(start);
    if (!armed) {
        pb_log("no permission to start: see Armed in the README\n");
        pb_log_save();
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    RtlCopyMemory(&pb->dxgk, dxgk, min(dxgk->Size, sizeof(pb->dxgk)));
    status = dxgk->DxgkCbGetDeviceInformation(dxgk->DeviceHandle, &info);
    if (NT_SUCCESS(status))
        status = find_ranges(pb, info.TranslatedResourceList);
    if (!NT_SUCCESS(status))
        goto fail;
    /* The engine stops once, at that job, so that the timeout path can be tested. */
    pb->test_hang = read_setting(&info.DeviceRegistryPath, L"TestHang");
    status = dxgk->DxgkCbMapMemory(dxgk->DeviceHandle, pb->mmio_pa, 512 << 10, FALSE, FALSE,
                                   MmNonCached, &va);
    if (!NT_SUCCESS(status))
        goto fail;
    pb->mmio = va;
    status = dxgk->DxgkCbMapMemory(dxgk->DeviceHandle, pb->gtt_pa, pb->aperture_bytes >> 10, FALSE,
                                   FALSE, MmNonCached, &va);
    if (!NT_SUCCESS(status))
        goto fail;
    pb->gtt = va;
    pb->pfn = ExAllocatePoolWithTag(NonPagedPool, pb->aperture_bytes >> 10, PB_TAG);
    pb->scratch = ExAllocatePoolWithTag(NonPagedPool, PAGE_SIZE, PB_TAG);
    if (!pb->pfn || !pb->scratch) {
        status = STATUS_NO_MEMORY;
        goto fail;
    }
    RtlZeroMemory(pb->pfn, pb->aperture_bytes >> 10);
    RtlZeroMemory(pb->scratch, PAGE_SIZE);
    pb->scratch_pfn = (ULONG)(MmGetPhysicalAddress(pb->scratch).QuadPart >> PAGE_SHIFT);
    status = pb_engine_start(pb);
    if (NT_SUCCESS(status))
        status = pb_display_start(pb);
    if (!NT_SUCCESS(status))
        goto fail;
    if (sgx_allowed) {
        pb_log("the SGX starts\n");
        pb_log_save(); /* the machine may stop here too */
        pb_sgx_start(pb);
    }
    if (video_allowed) {
        pb_log("the video decoder starts\n");
        pb_log_save(); /* and here */
        pb_video_start(pb);
    }
    pb_log_save();
    *sources = 1;
    *children = 1;
    return STATUS_SUCCESS;

fail:
    pb_log("the device did not start, 0x%08lx\n", status);
    pb_log_save();
    stop_device(pb);
    return status;
}

static NTSTATUS NTAPI set_power_state(const PVOID context, ULONG uid, DEVICE_POWER_STATE state,
                                      POWER_ACTION action)
{
    struct pb_adapter *pb = context;
    NTSTATUS status;

    UNREFERENCED_PARAMETER(action);
    if (uid != DISPLAY_ADAPTER_HW_ID)
        return STATUS_SUCCESS; /* the panel is off when its source is not visible */
    if (state != PowerDeviceD0) {
        if (pb->lit)
            pb_sgx_power(pb, FALSE);
        pb_display_sleep(pb);
        return STATUS_SUCCESS;
    }
    if (pb->lit) /* the first call follows the start */
        return STATUS_SUCCESS;
    status = pb_display_wake(pb);
    pb_sgx_power(pb, TRUE);
    return status;
}

/* Before a blue screen: Windows then draws in VGA mode. */
static void NTAPI reset_device(const PVOID context)
{
    pb_display_stop(context);
}

static BOOLEAN NTAPI interrupt(const PVOID context, ULONG message)
{
    UNREFERENCED_PARAMETER(message);
    /* Each may have fired. */
    return pb_sgx_interrupt(context) | pb_video_interrupt(context) | pb_display_interrupt(context);
}

static void NTAPI dpc(const PVOID context)
{
    struct pb_adapter *pb = context;

    pb_sgx_dpc(pb);
    pb_video_dpc(pb);
    pb->dxgk.DxgkCbNotifyDpc(pb->dxgk.DeviceHandle);
}

/* ---- The panel as the adapter's child ---- */

static NTSTATUS NTAPI query_child_relations(const PVOID context, PDXGK_CHILD_DESCRIPTOR child,
                                            ULONG bytes)
{
    UNREFERENCED_PARAMETER(context);
    if (bytes < 2 * sizeof(*child)) /* the last entry stays zero */
        return STATUS_BUFFER_TOO_SMALL;
    child->ChildDeviceType = TypeVideoOutput;
    child->ChildCapabilities.HpdAwareness = HpdAwarenessAlwaysConnected;
    child->ChildCapabilities.Type.VideoOutput.InterfaceTechnology = D3DKMDT_VOT_INTERNAL;
    child->ChildCapabilities.Type.VideoOutput.MonitorOrientationAwareness = D3DKMDT_MOA_NONE;
    child->ChildCapabilities.Type.VideoOutput.SupportsSdtvModes = FALSE;
    child->AcpiUid = 0;
    child->ChildUid = PB_TARGET;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI query_child_status(const PVOID context, PDXGK_CHILD_STATUS status,
                                         BOOLEAN non_destructive)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(non_destructive);
    if (status->Type != StatusConnection)
        return STATUS_NOT_SUPPORTED;
    status->HotPlug.Connected = TRUE;
    return STATUS_SUCCESS;
}

static NTSTATUS NTAPI query_device_descriptor(const PVOID context, ULONG uid,
                                              PDXGK_DEVICE_DESCRIPTOR descriptor)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(uid);
    UNREFERENCED_PARAMETER(descriptor);
    return STATUS_MONITOR_NO_DESCRIPTOR;
}

/* ---- Calls without a function here ---- */

static NTSTATUS NTAPI dispatch_io_request(const PVOID context, ULONG source,
                                          PVIDEO_REQUEST_PACKET packet)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(source);
    UNREFERENCED_PARAMETER(packet);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS NTAPI notify_acpi_event(const PVOID context, DXGK_EVENT_TYPE type, ULONG event,
                                        PVOID argument, PULONG flags)
{
    UNREFERENCED_PARAMETER(context);
    UNREFERENCED_PARAMETER(type);
    UNREFERENCED_PARAMETER(event);
    UNREFERENCED_PARAMETER(argument);
    *flags = 0;
    return STATUS_SUCCESS;
}

/* Percent. Windows takes the first two for mains and battery until the user chooses. */
static NTSTATUS brightness_levels(PVOID context, ULONG bytes, UCHAR *count, UCHAR *levels)
{
    static const UCHAR steps[] = {100, 40, 5, 10, 20, 30, 40, 50, 60, 70, 80, 90, 100};

    UNREFERENCED_PARAMETER(context);
    if (bytes < sizeof(steps))
        return STATUS_BUFFER_TOO_SMALL;
    RtlCopyMemory(levels, steps, sizeof(steps));
    *count = sizeof(steps);
    return STATUS_SUCCESS;
}

static NTSTATUS set_brightness(PVOID context, UCHAR percent)
{
    return pb_brightness_set(context, percent);
}

static NTSTATUS get_brightness(PVOID context, UCHAR *percent)
{
    *percent = pb_brightness(context);
    return STATUS_SUCCESS;
}

/* The adapter outlives every interface. */
static void NTAPI interface_reference(PVOID context)
{
    UNREFERENCED_PARAMETER(context);
}

static NTSTATUS NTAPI query_interface(const PVOID context, PQUERY_INTERFACE query)
{
    DXGK_BRIGHTNESS_INTERFACE *out = (void *)query->Interface;

    if (RtlCompareMemory(query->InterfaceType, &GUID_DEVINTERFACE_BRIGHTNESS, sizeof(GUID)) !=
            sizeof(GUID) ||
        query->Version != DXGK_BRIGHTNESS_INTERFACE_VERSION_1 || query->Size < sizeof(*out))
        return STATUS_NOT_SUPPORTED;
    out->Size = sizeof(*out);
    out->Version = DXGK_BRIGHTNESS_INTERFACE_VERSION_1;
    out->Context = context;
    out->InterfaceReference = interface_reference;
    out->InterfaceDereference = interface_reference;
    out->GetPossibleBrightness = brightness_levels;
    out->SetBrightness = set_brightness;
    out->GetBrightness = get_brightness;
    return STATUS_SUCCESS;
}

static void NTAPI control_etw_logging(BOOLEAN enable, ULONG flags, UCHAR level)
{
    UNREFERENCED_PARAMETER(enable);
    UNREFERENCED_PARAMETER(flags);
    UNREFERENCED_PARAMETER(level);
}

static void NTAPI unload(void)
{
}

static NTSTATUS APIENTRY acquire_swizzling_range(const HANDLE adapter,
                                                 DXGKARG_ACQUIRESWIZZLINGRANGE *args)
{
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(args);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY release_swizzling_range(const HANDLE adapter,
                                                 const DXGKARG_RELEASESWIZZLINGRANGE *args)
{
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(args);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY set_palette(const HANDLE adapter, const DXGKARG_SETPALETTE *args)
{
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(args);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY stop_capture(const HANDLE adapter, const DXGKARG_STOPCAPTURE *args)
{
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(args);
    return STATUS_NOT_SUPPORTED;
}

static NTSTATUS APIENTRY set_private_format(const HANDLE adapter,
                                            DXGKARG_SETDISPLAYPRIVATEDRIVERFORMAT *args)
{
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(args);
    return STATUS_NOT_SUPPORTED;
}

/* ---- Capabilities ---- */

static NTSTATUS query_segment(const struct pb_adapter *pb, const DXGKARG_QUERYADAPTERINFO *args)
{
    DXGK_QUERYSEGMENTOUT *out = args->pOutputData;
    DXGK_SEGMENTDESCRIPTOR *segment = out->pSegmentDescriptor;

    if (args->OutputDataSize < sizeof(*out))
        return STATUS_BUFFER_TOO_SMALL;
    if (segment) { /* the second call brings the array */
        RtlZeroMemory(segment, sizeof(*segment));
        segment->BaseAddress.LowPart = pb->segment_base;
        segment->CpuTranslatedAddress.QuadPart = pb->aperture_pa.QuadPart + pb->segment_base;
        segment->Size = pb->segment_bytes;
        segment->CommitLimit = pb->segment_bytes;
        segment->Flags.Aperture = 1;
        segment->Flags.CpuVisible = 1;
        segment->Flags.CacheCoherent = 1;
    }
    out->NbSegment = 1;
    out->PagingBufferSegmentId = 0;
    out->PagingBufferSize = PB_DMA_BYTES;
    out->PagingBufferPrivateDataSize = PB_PRIVATE_BYTES;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY query_adapter_info(const HANDLE adapter,
                                            const DXGKARG_QUERYADAPTERINFO *args)
{
    struct pb_adapter *pb = adapter;

    switch (args->Type) {
    case DXGKQAITYPE_UMDRIVERPRIVATE: {
        struct pbwddm_adapter *a = args->pOutputData;

        if (args->OutputDataSize < sizeof(*a))
            return STATUS_BUFFER_TOO_SMALL;
        RtlZeroMemory(a, sizeof(*a));
        a->magic = PBWDDM_MAGIC;
        a->version = PBWDDM_VERSION;
        a->pci_device = 0x8108;
        a->flags = pb->sgx && !pb->sgx_lost ? PBWDDM_ADAPTER_SGX : 0;
        if (a->flags && pb->video && sgx_video())
            a->flags |= PBWDDM_ADAPTER_VIDEO;
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_DRIVERCAPS: {
        DXGK_DRIVERCAPS caps = {0};

        caps.HighestAcceptableAddress.LowPart = 0xffffffff;
        caps.MaxAllocationListSlotId = PB_USES;
        caps.ApertureSegmentCommitLimit = pb->segment_bytes;
        caps.MaxPointerWidth = 64;
        caps.MaxPointerHeight = 64;
        caps.PointerCaps.Monochrome = 1;
        caps.PointerCaps.Color = 1;
        caps.PresentationCaps.NoScreenToScreenBlt = 1;
        caps.PresentationCaps.NoOverlapScreenBlt = 1;
        caps.MaxQueuedFlipOnVSync = 1;
        /* The plane takes its base at the vblank in either case. Without the second Windows drops the
         * flips of a program that does not wait. */
        caps.FlipCaps.FlipOnVSyncMmIo = 1;
        caps.FlipCaps.FlipImmediateMmIo = 1;
        caps.SchedulingCaps.MultiEngineAware = 1;
        caps.GpuEngineTopology.NbAsymetricProcessingNodes = 1;
        caps.WDDMVersion = DXGKDDI_WDDMv1;
        RtlCopyMemory(args->pOutputData, &caps, min(args->OutputDataSize, sizeof(caps)));
        return STATUS_SUCCESS;
    }
    case DXGKQAITYPE_QUERYSEGMENT:
        return query_segment(pb, args);
    default:
        return STATUS_NOT_SUPPORTED;
    }
}

/* ---- Scanout and pointer ---- */

static NTSTATUS APIENTRY set_source_address(const HANDLE adapter,
                                            const DXGKARG_SETVIDPNSOURCEADDRESS *args)
{
    const struct pb_allocation *a = args->hAllocation;

    if (args->VidPnSourceId != PB_SOURCE || args->PrimarySegment != PB_SEGMENT)
        return STATUS_INVALID_PARAMETER;
    pb_display_base(adapter, args->PrimaryAddress.LowPart,
                    a ? a->desc.pitch : ((struct pb_adapter *)adapter)->stride);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY set_source_visibility(const HANDLE adapter,
                                               const DXGKARG_SETVIDPNSOURCEVISIBILITY *args)
{
    if (args->VidPnSourceId != PB_SOURCE)
        return STATUS_INVALID_PARAMETER;
    pb_display_visible(adapter, args->Visible);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY get_scan_line(const HANDLE adapter, DXGKARG_GETSCANLINE *args)
{
    ULONG line;

    pb_display_scanline(adapter, &line, &args->InVerticalBlank);
    args->ScanLine = line;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY control_interrupt(const HANDLE adapter, const DXGK_INTERRUPT_TYPE type,
                                           BOOLEAN enable)
{
    if (type != DXGK_INTERRUPT_CRTC_VSYNC)
        return STATUS_NOT_SUPPORTED;
    pb_display_vsync(adapter, enable);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY set_pointer_position(const HANDLE adapter,
                                              const DXGKARG_SETPOINTERPOSITION *args)
{
    pb_cursor_position(adapter, args);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY set_pointer_shape(const HANDLE adapter,
                                           const DXGKARG_SETPOINTERSHAPE *args)
{
    return pb_cursor_shape(adapter, args);
}

/* ---- Fences and timeouts ---- */

static NTSTATUS APIENTRY preempt_command(const HANDLE adapter, const DXGKARG_PREEMPTCOMMAND *args)
{
    /* Everything queued before the request completes first. */
    return pb_engine_push(adapter, NULL, args->PreemptionFenceId);
}

static NTSTATUS APIENTRY query_current_fence(const HANDLE adapter, DXGKARG_QUERYCURRENTFENCE *args)
{
    args->CurrentFence = ((struct pb_adapter *)adapter)->completed_fence;
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY reset_from_timeout(const HANDLE adapter)
{
    pb_sgx_permit(PB_SGX_DOUBT);
    pb_log("timeout: the engine drops its queue\n");
    pb_log_save();
    /* Windows stops with a blue screen where the SGX may still write to memory. */
    return pb_engine_reset(adapter) ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

static NTSTATUS APIENTRY restart_from_timeout(const HANDLE adapter)
{
    pb_sgx_restart(adapter);
    return STATUS_SUCCESS;
}

static NTSTATUS APIENTRY collect_debug_info(const HANDLE adapter,
                                            const DXGKARG_COLLECTDBGINFO *args)
{
    const struct pb_adapter *pb = adapter;
    ULONG state[] = {PBWDDM_MAGIC, pb->head, pb->tail, pb->completed_fence, pb->hung, pb->base};

    RtlCopyMemory(args->pBuffer, state, min(args->BufferSize, sizeof(state)));
    return STATUS_SUCCESS;
}

/* ---- Entry ---- */

/* What the WDK's displib.lib does; the WDK packages carry no 32-bit copy of it. Loads the graphics
 * kernel, asks its device for the registration function and calls that. */
#define IOCTL_REGISTER_MINIPORT CTL_CODE(FILE_DEVICE_VIDEO, 0xf, METHOD_NEITHER, FILE_ANY_ACCESS)
typedef NTSTATUS NTAPI register_miniport(PDRIVER_OBJECT, PUNICODE_STRING,
                                         DRIVER_INITIALIZATION_DATA *);

static NTSTATUS initialize(PDRIVER_OBJECT driver, PUNICODE_STRING path,
                           DRIVER_INITIALIZATION_DATA *data)
{
    UNICODE_STRING service =
        RTL_CONSTANT_STRING(L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\DXGKrnl");
    UNICODE_STRING name = RTL_CONSTANT_STRING(L"\\Device\\DxgKrnl");
    register_miniport *entry = NULL;
    IO_STATUS_BLOCK io;
    DEVICE_OBJECT *device;
    FILE_OBJECT *file;
    NTSTATUS status;
    KEVENT done;
    IRP *irp;

    status = ZwLoadDriver(&service);
    if (!NT_SUCCESS(status) && status != STATUS_IMAGE_ALREADY_LOADED)
        return status;
    status = IoGetDeviceObjectPointer(&name, FILE_ALL_ACCESS, &file, &device);
    if (!NT_SUCCESS(status))
        return status;
    KeInitializeEvent(&done, NotificationEvent, FALSE);
    irp = IoBuildDeviceIoControlRequest(IOCTL_REGISTER_MINIPORT, device, NULL, 0, &entry,
                                        sizeof(entry), TRUE, &done, &io);
    if (irp) {
        status = IoCallDriver(device, irp);
        if (status == STATUS_PENDING) {
            KeWaitForSingleObject(&done, Executive, KernelMode, FALSE, NULL);
            status = io.Status;
        }
    } else {
        status = STATUS_INSUFFICIENT_RESOURCES;
    }
    if (NT_SUCCESS(status))
        status = entry ? entry(driver, path, data) : STATUS_NOT_SUPPORTED;
    ObDereferenceObject(file);
    return status;
}

DRIVER_INITIALIZE DriverEntry;
NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING path)
{
    /* No overlay function: Windows 7 refuses a table that has some of the four. */
    static DRIVER_INITIALIZATION_DATA data = {
        .Version = DXGKDDI_INTERFACE_VERSION_WIN7,
        .DxgkDdiAddDevice = add_device,
        .DxgkDdiStartDevice = start_device,
        .DxgkDdiStopDevice = stop_device,
        .DxgkDdiRemoveDevice = remove_device,
        .DxgkDdiDispatchIoRequest = dispatch_io_request,
        .DxgkDdiInterruptRoutine = interrupt,
        .DxgkDdiDpcRoutine = dpc,
        .DxgkDdiQueryChildRelations = query_child_relations,
        .DxgkDdiQueryChildStatus = query_child_status,
        .DxgkDdiQueryDeviceDescriptor = query_device_descriptor,
        .DxgkDdiSetPowerState = set_power_state,
        .DxgkDdiNotifyAcpiEvent = notify_acpi_event,
        .DxgkDdiResetDevice = reset_device,
        .DxgkDdiUnload = unload,
        .DxgkDdiQueryInterface = query_interface,
        .DxgkDdiControlEtwLogging = control_etw_logging,
        .DxgkDdiQueryAdapterInfo = query_adapter_info,
        .DxgkDdiCreateDevice = pb_create_device,
        .DxgkDdiCreateAllocation = pb_create_allocation,
        .DxgkDdiDestroyAllocation = pb_destroy_allocation,
        .DxgkDdiDescribeAllocation = pb_describe_allocation,
        .DxgkDdiGetStandardAllocationDriverData = pb_standard_allocation,
        .DxgkDdiAcquireSwizzlingRange = acquire_swizzling_range,
        .DxgkDdiReleaseSwizzlingRange = release_swizzling_range,
        .DxgkDdiPatch = pb_patch,
        .DxgkDdiSubmitCommand = pb_submit_command,
        .DxgkDdiPreemptCommand = preempt_command,
        .DxgkDdiBuildPagingBuffer = pb_build_paging_buffer,
        .DxgkDdiSetPalette = set_palette,
        .DxgkDdiSetPointerPosition = set_pointer_position,
        .DxgkDdiSetPointerShape = set_pointer_shape,
        .DxgkDdiResetFromTimeout = reset_from_timeout,
        .DxgkDdiRestartFromTimeout = restart_from_timeout,
        .DxgkDdiEscape = pb_escape,
        .DxgkDdiCollectDbgInfo = collect_debug_info,
        .DxgkDdiQueryCurrentFence = query_current_fence,
        .DxgkDdiIsSupportedVidPn = pb_is_supported_vidpn,
        .DxgkDdiRecommendFunctionalVidPn = pb_recommend_functional_vidpn,
        .DxgkDdiEnumVidPnCofuncModality = pb_enum_cofunc_modality,
        .DxgkDdiSetVidPnSourceAddress = set_source_address,
        .DxgkDdiSetVidPnSourceVisibility = set_source_visibility,
        .DxgkDdiCommitVidPn = pb_commit_vidpn,
        .DxgkDdiUpdateActiveVidPnPresentPath = pb_update_path,
        .DxgkDdiRecommendMonitorModes = pb_recommend_monitor_modes,
        .DxgkDdiRecommendVidPnTopology = pb_recommend_topology,
        .DxgkDdiGetScanLine = get_scan_line,
        .DxgkDdiStopCapture = stop_capture,
        .DxgkDdiControlInterrupt = control_interrupt,
        .DxgkDdiDestroyDevice = pb_destroy_device,
        .DxgkDdiOpenAllocation = pb_open_allocation,
        .DxgkDdiCloseAllocation = pb_close_allocation,
        .DxgkDdiRender = pb_render,
        .DxgkDdiPresent = pb_present,
        .DxgkDdiCreateContext = pb_create_context,
        .DxgkDdiDestroyContext = pb_destroy_context,
        .DxgkDdiSetDisplayPrivateDriverFormat = set_private_format,
        .DxgkDdiQueryVidPnHWCapability = pb_query_vidpn_hw,
    };
    NTSTATUS status;

    RtlCopyMemory(service_path, path->Buffer, min(path->Length, sizeof(service_path) - 2));
    log_count = 0;
    armed = driver_armed(path, L"Armed");
    sgx_allowed = armed && driver_armed(path, L"Sgx");
    video_allowed = sgx_allowed && driver_armed(path, L"Video");
    status = initialize(driver, path, &data);
    pb_log("driver loaded, 0x%08lx\n", status);
    pb_log_save(); /* in place of the last load's */
    return status;
}
