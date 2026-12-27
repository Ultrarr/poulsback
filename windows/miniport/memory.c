/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* Allocations, and what turns presents and paging into packets for the software engine. All memory
 * is one aperture segment: system pages that Windows maps into the GTT. */
#include "miniport.h"

/* ---- Allocations ---- */

static ULONG bytes_per_pixel(ULONG format)
{
    switch (format) {
    case D3DDDIFMT_A8R8G8B8:
    case D3DDDIFMT_X8R8G8B8:
        return 4;
    case D3DDDIFMT_R5G6B5:
        return 2;
    default:
        return 0;
    }
}

/* Private data comes from user mode. Formats the miniport cannot copy pass with a pitch and a size
 * that agree: only the user-mode driver looks into those. */
static NTSTATUS check_allocation(const struct pb_adapter *pb, const struct pbwddm_allocation *a)
{
    ULONG bpp = bytes_per_pixel(a->format);

    if (a->magic != PBWDDM_MAGIC || a->version != PBWDDM_VERSION)
        return STATUS_INVALID_PARAMETER;
    if (!a->width || !a->height || a->width > 8192 || a->height > 8192 || !a->pitch ||
        a->pitch % PBWDDM_PITCH_ALIGN || a->pitch > 65536 || a->pitch < a->width * bpp)
        return STATUS_INVALID_PARAMETER;
    if (!a->size || a->size % PAGE_SIZE || a->size > pb->segment_bytes ||
        (bpp && a->size < a->pitch * a->height))
        return STATUS_INVALID_PARAMETER;
    if (a->kind == PBWDDM_ALLOCATION_PRIMARY &&
        (bpp != 4 || a->width != pb->width || a->height != pb->height || a->source != PB_SOURCE ||
         (a->flags & PBWDDM_ALLOCATION_CACHED_FLAG)))
        return STATUS_INVALID_PARAMETER;
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY pb_create_allocation(const HANDLE adapter, DXGKARG_CREATEALLOCATION *args)
{
    struct pb_adapter *pb = adapter;
    NTSTATUS status = STATUS_SUCCESS;
    ULONG n;

    for (n = 0; n < args->NumAllocations; n++) {
        DXGK_ALLOCATIONINFO *info = &args->pAllocationInfo[n];
        struct pb_allocation *a;

        if (info->PrivateDriverDataSize != sizeof(a->desc)) {
            status = STATUS_INVALID_PARAMETER;
            break;
        }
        a = ExAllocatePoolWithTag(NonPagedPool, sizeof(*a), PB_TAG);
        if (!a) {
            status = STATUS_NO_MEMORY;
            break;
        }
        RtlCopyMemory(&a->desc, info->pPrivateDriverData, sizeof(a->desc));
        status = check_allocation(pb, &a->desc);
        if (!NT_SUCCESS(status)) {
            pb_log("allocation refused: kind %u format %u %ux%u pitch %u size %u\n", a->desc.kind,
                   a->desc.format, a->desc.width, a->desc.height, a->desc.pitch, a->desc.size);
            ExFreePoolWithTag(a, PB_TAG);
            break;
        }
        status = pb_sgx_surface_create(pb, a);
        if (!NT_SUCCESS(status)) {
            ExFreePoolWithTag(a, PB_TAG);
            break;
        }
        /* Scanout starts on 256 KiB, as under Linux. */
        info->Alignment = a->desc.kind == PBWDDM_ALLOCATION_PRIMARY ? 256 << 10 : PAGE_SIZE;
        info->Size = a->desc.size;
        info->PitchAlignedSize = 0;
        info->HintedBank.Value = 0;
        info->PreferredSegment.Value = 0;
        info->SupportedReadSegmentSet = 1u << (PB_SEGMENT - 1);
        info->SupportedWriteSegmentSet = 1u << (PB_SEGMENT - 1);
        info->EvictionSegmentSet = 0;
        info->MaximumRenamingListLength = 0;
        info->hAllocation = a;
        info->Flags.Value = 0;
        info->Flags.CpuVisible = 1;
        info->Flags.Cached = !!(a->desc.flags & PBWDDM_ALLOCATION_CACHED_FLAG);
        info->pAllocationUsageHint = NULL;
        info->AllocationPriority = a->desc.kind == PBWDDM_ALLOCATION_PRIMARY
                                       ? D3DDDI_ALLOCATIONPRIORITY_MAXIMUM
                                       : D3DDDI_ALLOCATIONPRIORITY_NORMAL;
    }
    while (!NT_SUCCESS(status) && n--) {
        pb_sgx_surface_destroy(pb, args->pAllocationInfo[n].hAllocation);
        ExFreePoolWithTag(args->pAllocationInfo[n].hAllocation, PB_TAG);
        args->pAllocationInfo[n].hAllocation = NULL;
    }
    return status;
}

NTSTATUS APIENTRY pb_destroy_allocation(const HANDLE adapter, const DXGKARG_DESTROYALLOCATION *args)
{
    for (ULONG i = 0; i < args->NumAllocations; i++) {
        pb_sgx_surface_destroy(adapter, args->pAllocationList[i]);
        ExFreePoolWithTag(args->pAllocationList[i], PB_TAG);
    }
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY pb_describe_allocation(const HANDLE adapter, DXGKARG_DESCRIBEALLOCATION *args)
{
    const struct pbwddm_allocation *a = &((struct pb_allocation *)args->hAllocation)->desc;

    UNREFERENCED_PARAMETER(adapter);
    args->Width = a->width;
    args->Height = a->height;
    args->Format = a->format;
    args->MultisampleMethod.NumSamples = 0;
    args->MultisampleMethod.NumQualityLevels = 0;
    args->RefreshRate.Numerator = a->refresh_numerator;
    args->RefreshRate.Denominator = a->refresh_denominator;
    args->PrivateDriverFormatAttribute = 0;
    return STATUS_SUCCESS;
}

/* The first call has no buffers and asks for their sizes. */
NTSTATUS APIENTRY pb_standard_allocation(const HANDLE adapter,
                                         DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA *args)
{
    struct pbwddm_allocation a = {.magic = PBWDDM_MAGIC,
                                  .version = PBWDDM_VERSION,
                                  .format = D3DDDIFMT_X8R8G8B8,
                                  .flags =
                                      PBWDDM_ALLOCATION_CPU_FLAG | PBWDDM_ALLOCATION_CACHED_FLAG};
    ULONG bpp;
    UINT *pitch = NULL;

    UNREFERENCED_PARAMETER(adapter);
    args->ResourcePrivateDriverDataSize = 0;
    if (!args->pAllocationPrivateDriverData) {
        args->AllocationPrivateDriverDataSize = sizeof(a);
        return STATUS_SUCCESS;
    }
    if (args->AllocationPrivateDriverDataSize < sizeof(a))
        return STATUS_BUFFER_TOO_SMALL;
    switch (args->StandardAllocationType) {
    case D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE: {
        const D3DKMDT_SHAREDPRIMARYSURFACEDATA *s = args->pCreateSharedPrimarySurfaceData;

        a.kind = PBWDDM_ALLOCATION_PRIMARY;
        a.flags = PBWDDM_ALLOCATION_CPU_FLAG;
        a.width = s->Width;
        a.height = s->Height;
        a.format = s->Format;
        a.source = s->VidPnSourceId;
        a.refresh_numerator = s->RefreshRate.Numerator;
        a.refresh_denominator = s->RefreshRate.Denominator;
        break;
    }
    case D3DKMDT_STANDARDALLOCATION_SHADOWSURFACE:
        a.kind = PBWDDM_ALLOCATION_SHADOW;
        a.width = args->pCreateShadowSurfaceData->Width;
        a.height = args->pCreateShadowSurfaceData->Height;
        a.format = args->pCreateShadowSurfaceData->Format;
        pitch = &args->pCreateShadowSurfaceData->Pitch;
        break;
    case D3DKMDT_STANDARDALLOCATION_STAGINGSURFACE: /* no format: 32 bits */
        a.kind = PBWDDM_ALLOCATION_STAGING;
        a.width = args->pCreateStagingSurfaceData->Width;
        a.height = args->pCreateStagingSurfaceData->Height;
        pitch = &args->pCreateStagingSurfaceData->Pitch;
        break;
    case D3DKMDT_STANDARDALLOCATION_GDISURFACE:
        a.kind = PBWDDM_ALLOCATION_GDI;
        a.width = args->pCreateGdiSurfaceData->Width;
        a.height = args->pCreateGdiSurfaceData->Height;
        a.format = args->pCreateGdiSurfaceData->Format;
        pitch = &args->pCreateGdiSurfaceData->Pitch;
        break;
    default:
        return STATUS_NOT_SUPPORTED;
    }
    bpp = bytes_per_pixel(a.format);
    if (!bpp || a.width > 8192 || a.height > 8192)
        return STATUS_NOT_SUPPORTED;
    a.pitch = pbwddm_pitch(a.width, bpp);
    a.size = pbwddm_size(a.pitch, a.height);
    if (pitch)
        *pitch = a.pitch;
    RtlCopyMemory(args->pAllocationPrivateDriverData, &a, sizeof(a));
    return STATUS_SUCCESS;
}

/* A device adds nothing to an allocation: its handle is the allocation itself. */
NTSTATUS APIENTRY pb_open_allocation(const HANDLE device, const DXGKARG_OPENALLOCATION *args)
{
    struct pb_adapter *pb = ((struct pb_device *)device)->pb;

    for (ULONG i = 0; i < args->NumAllocations; i++) {
        DXGKARGCB_GETHANDLEDATA get = {.hObject = args->pOpenAllocation[i].hAllocation,
                                       .Type = DXGK_HANDLE_ALLOCATION};

        args->pOpenAllocation[i].hDeviceSpecificAllocation = pb->dxgk.DxgkCbGetHandleData(&get);
        if (!args->pOpenAllocation[i].hDeviceSpecificAllocation)
            return STATUS_INVALID_HANDLE;
    }
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY pb_close_allocation(const HANDLE device, const DXGKARG_CLOSEALLOCATION *args)
{
    UNREFERENCED_PARAMETER(device);
    UNREFERENCED_PARAMETER(args);
    return STATUS_SUCCESS;
}

/* ---- Devices and contexts ---- */

NTSTATUS APIENTRY pb_create_device(const HANDLE adapter, DXGKARG_CREATEDEVICE *args)
{
    struct pb_device *d = ExAllocatePoolWithTag(NonPagedPool, sizeof(*d), PB_TAG);

    if (!d)
        return STATUS_NO_MEMORY;
    d->pb = adapter;
    d->client = NULL;
    if (d->pb->sgx && !args->Flags.SystemDevice) {
        d->client = sgx_client_create();
        if (!d->client) {
            ExFreePoolWithTag(d, PB_TAG);
            return STATUS_NO_MEMORY;
        }
    }
    args->hDevice = d;
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY pb_destroy_device(const HANDLE device)
{
    struct pb_device *d = device;

    if (d->client)
        sgx_client_destroy(d->client);
    ExFreePoolWithTag(d, PB_TAG);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY pb_create_context(const HANDLE device, DXGKARG_CREATECONTEXT *args)
{
    if (args->NodeOrdinal)
        return STATUS_INVALID_PARAMETER;
    args->hContext = device; /* a context has no state */
    args->ContextInfo.DmaBufferSize = PB_DMA_BYTES;
    args->ContextInfo.DmaBufferSegmentSet = 0;
    args->ContextInfo.DmaBufferPrivateDataSize = PB_PRIVATE_BYTES;
    args->ContextInfo.AllocationListSize = PB_USES;
    args->ContextInfo.PatchLocationListSize = PB_USES;
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY pb_destroy_context(const HANDLE context)
{
    UNREFERENCED_PARAMETER(context);
    return STATUS_SUCCESS;
}

/* ---- Packets ---- */

#define PACKET_BYTES(field, n) (FIELD_OFFSET(struct pb_packet, field) + (n) * 4u)
#define COPY_BYTES(n) (FIELD_OFFSET(struct pb_packet, copy.rects) + (n) * sizeof(RECT))

/* Claims one dword of the DMA buffer, which holds no commands, and the packet's private bytes. */
static struct pb_packet *packet_start(void **dma, ULONG dma_bytes, void **private,
                                      ULONG private_bytes, ULONG op, ULONG need)
{
    struct pb_packet *p = *private;

    if (dma_bytes < 2 * sizeof(ULONG) || private_bytes < need)
        return NULL;
    RtlZeroMemory(*dma, 2 * sizeof(ULONG));
    *dma = (UCHAR *)*dma + 2 * sizeof(ULONG);
    RtlZeroMemory(p, min(need, sizeof(*p)));
    p->magic = PB_PACKET_MAGIC;
    p->op = op;
    return p;
}

static void packet_end(void **private, ULONG bytes)
{
    struct pb_packet *p = *private;

    p->bytes = (bytes + 7) & ~7u;
    *private = (UCHAR *)p + p->bytes;
}

static BOOLEAN rect_inside(const RECT *r, const struct pbwddm_allocation *a)
{
    return r->left >= 0 && r->top >= 0 && r->left < r->right && r->top < r->bottom &&
           r->right <= (LONG)a->width && r->bottom <= (LONG)a->height;
}

/* False when nothing is left. */
static BOOLEAN clip(RECT *r, const RECT *to)
{
    r->left = max(r->left, to->left);
    r->top = max(r->top, to->top);
    r->right = min(r->right, to->right);
    r->bottom = min(r->bottom, to->bottom);
    return r->left < r->right && r->top < r->bottom;
}

static BOOLEAN sane(const RECT *r)
{
    return r->left > -32768 && r->top > -32768 && r->right < 32768 && r->bottom < 32768 &&
           r->left < r->right && r->top < r->bottom;
}

/* ID is what the packet knows the allocation by. */
static void patch_entry(D3DDDI_PATCHLOCATIONLIST **out, ULONG index, ULONG id, ULONG at)
{
    D3DDDI_PATCHLOCATIONLIST *entry = (*out)++;

    RtlZeroMemory(entry, sizeof(*entry));
    entry->AllocationIndex = index;
    entry->DriverId = id;
    entry->PatchOffset = at;
}

/* Windows skips DxgkDdiPatch when the addresses in the list already hold, so a packet takes them at
 * once and DxgkDdiPatch only corrects them. */
static ULONG address_of(const DXGK_ALLOCATIONLIST *a)
{
    return a->SegmentId == PB_SEGMENT ? a->PhysicalAddress.LowPart : 0;
}

NTSTATUS APIENTRY pb_render(const HANDLE context, DXGKARG_RENDER *args)
{
    struct pb_device *device = context;
    struct pbwddm_command command = {0};
    ULONG need = sizeof(struct pb_packet), count = 0;
    struct pb_packet *p;
    BOOLEAN run;

    if (args->CommandLength < sizeof(command))
        return STATUS_INVALID_USER_BUFFER;
    __try {
        RtlCopyMemory(&command, args->pCommand, sizeof(command));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return STATUS_INVALID_USER_BUFFER;
    }
    run = command.op == PBWDDM_COMMAND_RUN;
    if (command.magic != PBWDDM_MAGIC || command.version != PBWDDM_VERSION ||
        command.size != sizeof(command) || (!run && command.op != PBWDDM_COMMAND_NONE))
        return STATUS_INVALID_USER_BUFFER;
    if (run) {
        count = args->AllocationListSize;
        if (!device->client || count > PB_USES)
            return STATUS_INVALID_USER_BUFFER;
        if (args->PatchLocationListOutSize < count)
            return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
        need = max(need, FIELD_OFFSET(struct pb_packet, run.use) + count * sizeof(struct pb_use));
    }
    p = packet_start(&args->pDmaBuffer, args->DmaSize, &args->pDmaBufferPrivateData,
                     args->DmaBufferPrivateDataSize, run ? PB_OP_RUN : PB_OP_NONE, need);
    if (!p)
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    if (device && device->client) {
        p->run.client = device->client;
        p->run.job = run ? command.job : sgx_jobs_mark(device->client);
    }
    for (ULONG i = 0; i < count; i++) {
        const DXGK_ALLOCATIONLIST *a = &args->pAllocationList[i];

        if (!a->hDeviceSpecificAllocation) /* Windows left the slot empty */
            continue;
        p->run.use[p->run.count].allocation = a->hDeviceSpecificAllocation;
        p->run.use[p->run.count].address = address_of(a);
        patch_entry(&args->pPatchLocationListOut, i, p->run.count++, 0);
    }
    packet_end(&args->pDmaBufferPrivateData, need);
    return STATUS_SUCCESS;
}

static NTSTATUS present(DXGKARG_PRESENT *args)
{
    const DXGK_ALLOCATIONLIST *list = args->pAllocationList;
    const struct pbwddm_allocation *dst, *src = NULL;
    const RECT whole = args->DstRect, *rects = args->SubRectCnt ? args->pDstSubRects : &whole;
    ULONG total = args->SubRectCnt ? args->SubRectCnt : 1, i;
    BOOLEAN fill = args->Flags.ColorFill;
    struct pb_packet *p;

    if (args->Flags.Flip) {
        /* No DMA buffer comes with a flip by registers: DxgkDdiSetVidPnSourceAddress does it. */
        const struct pb_allocation *shown =
            list[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation;

        return shown && shown->desc.kind == PBWDDM_ALLOCATION_PRIMARY ? STATUS_SUCCESS
                                                                      : STATUS_INVALID_PARAMETER;
    }
    if (!fill && !args->Flags.Blt)
        return STATUS_NOT_SUPPORTED;
    if (args->Flags.SrcColorKey || args->Flags.DstColorKey || args->Flags.LinearToSrgb ||
        args->Flags.Rotate)
        return STATUS_NOT_SUPPORTED;
    if (!list[DXGK_PRESENT_DESTINATION_INDEX].hDeviceSpecificAllocation ||
        (!fill && !list[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation))
        return STATUS_INVALID_PARAMETER;
    dst = &((struct pb_allocation *)list[DXGK_PRESENT_DESTINATION_INDEX].hDeviceSpecificAllocation)
               ->desc;
    if (!fill)
        src = &((struct pb_allocation *)list[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation)
                   ->desc;
    if (bytes_per_pixel(dst->format) != 4 || (src && bytes_per_pixel(src->format) != 4))
        return STATUS_GRAPHICS_CANNOTCOLORCONVERT;
    if (!sane(&args->DstRect) || (src && !rect_inside(&args->SrcRect, src)))
        return STATUS_INVALID_PARAMETER;
    if (args->PatchLocationListOutSize < 2)
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    p = packet_start(&args->pDmaBuffer, args->DmaSize, &args->pDmaBufferPrivateData,
                     args->DmaBufferPrivateDataSize, fill ? PB_OP_FILL : PB_OP_COPY, COPY_BYTES(1));
    if (!p)
        return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
    p->copy.dst.address = address_of(&list[DXGK_PRESENT_DESTINATION_INDEX]);
    p->copy.dst.pitch = dst->pitch;
    p->copy.dst.cached = !!(dst->flags & PBWDDM_ALLOCATION_CACHED_FLAG);
    p->copy.dst_rect = args->DstRect;
    p->copy.color = args->Color;
    if (src) {
        p->copy.src.address = address_of(&list[DXGK_PRESENT_SOURCE_INDEX]);
        p->copy.src.pitch = src->pitch;
        p->copy.src.cached = !!(src->flags & PBWDDM_ALLOCATION_CACHED_FLAG);
        p->copy.src_rect = args->SrcRect;
    }
    for (i = args->MultipassOffset; i < total; i++) {
        const RECT bounds = {0, 0, dst->width, dst->height};
        RECT r = rects[i];

        if (!clip(&r, &args->DstRect) || !clip(&r, &bounds))
            continue;
        if (COPY_BYTES(p->copy.count + 1) > args->DmaBufferPrivateDataSize)
            break;
        p->copy.rects[p->copy.count++] = r;
    }
    packet_end(&args->pDmaBufferPrivateData, COPY_BYTES(max(p->copy.count, 1)));
    patch_entry(&args->pPatchLocationListOut, DXGK_PRESENT_DESTINATION_INDEX,
                DXGK_PRESENT_DESTINATION_INDEX, 0);
    if (src)
        patch_entry(&args->pPatchLocationListOut, DXGK_PRESENT_SOURCE_INDEX,
                    DXGK_PRESENT_SOURCE_INDEX, 4);
    args->MultipassOffset = i;
    return i < total ? STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER : STATUS_SUCCESS;
}

NTSTATUS APIENTRY pb_present(const HANDLE context, DXGKARG_PRESENT *args)
{
    static volatile LONG refused;
    const ULONG first = args->MultipassOffset;
    const NTSTATUS status = present(args);

    UNREFERENCED_PARAMETER(context);
    /* A full buffer after some rectangles is progress. The window manager repeats a failed frame. */
    if (!NT_SUCCESS(status) && args->MultipassOffset == first &&
        InterlockedIncrement(&refused) <= 16)
        pb_log("present refused, 0x%08lx: flags %x dma %u private %u patches %u pass %u rects %u "
               "source %p to %ld,%ld-%ld,%ld\n",
               status, args->Flags.Value, args->DmaSize, args->DmaBufferPrivateDataSize,
               args->PatchLocationListOutSize, first, args->SubRectCnt,
               args->pAllocationList[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation,
               args->DstRect.left, args->DstRect.top, args->DstRect.right, args->DstRect.bottom);
    return status;
}

/* A failure here stops Windows, so an operation that has no path says so in the log first. */
NTSTATUS APIENTRY pb_build_paging_buffer(const HANDLE adapter, DXGKARG_BUILDPAGINGBUFFER *args)
{
    struct pb_adapter *pb = adapter;
    ULONG first, count, done = 0, room, need;
    struct pb_packet *p;

    switch (args->Operation) {
    case DXGK_OPERATION_MAP_APERTURE_SEGMENT:
    case DXGK_OPERATION_UNMAP_APERTURE_SEGMENT: {
        BOOLEAN map = args->Operation == DXGK_OPERATION_MAP_APERTURE_SEGMENT;

        first =
            map ? args->MapApertureSegment.OffsetInPages : args->UnmapApertureSegment.OffsetInPages;
        count =
            map ? args->MapApertureSegment.NumberOfPages : args->UnmapApertureSegment.NumberOfPages;
        if (count > pb->segment_bytes >> PAGE_SHIFT ||
            first > (pb->segment_bytes >> PAGE_SHIFT) - count)
            return STATUS_INVALID_PARAMETER;
        first += pb->segment_base >> PAGE_SHIFT;
        need = PACKET_BYTES(pages.pfn, 1);
        if (map) {
            done = args->MultipassOffset;
            if (args->DmaBufferPrivateDataSize < need)
                return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
            room = (args->DmaBufferPrivateDataSize - PACKET_BYTES(pages.pfn, 0)) / 4;
            count = min(count - done, room);
            need = PACKET_BYTES(pages.pfn, max(count, 1));
        }
        p = packet_start(&args->pDmaBuffer, args->DmaSize, &args->pDmaBufferPrivateData,
                         args->DmaBufferPrivateDataSize, map ? PB_OP_MAP : PB_OP_UNMAP, need);
        if (!p)
            return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
        p->pages.first = first + done;
        p->pages.count = count;
        for (ULONG i = 0; map && i < count; i++)
            p->pages.pfn[i] = MmGetMdlPfnArray(
                args->MapApertureSegment.pMdl)[args->MapApertureSegment.MdlOffset + done + i];
        packet_end(&args->pDmaBufferPrivateData, need);
        if (map && done + count < args->MapApertureSegment.NumberOfPages) {
            args->MultipassOffset = done + count;
            return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
        }
        return STATUS_SUCCESS;
    }
    case DXGK_OPERATION_FILL:
        need = sizeof(*p);
        if (args->Fill.Destination.SegmentId != PB_SEGMENT)
            break;
        p = packet_start(&args->pDmaBuffer, args->DmaSize, &args->pDmaBufferPrivateData,
                         args->DmaBufferPrivateDataSize, PB_OP_PATTERN, need);
        if (!p)
            return STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER;
        p->pattern.address = args->Fill.Destination.SegmentAddress.LowPart;
        p->pattern.size = args->Fill.FillSize;
        p->pattern.pattern = args->Fill.FillPattern;
        packet_end(&args->pDmaBufferPrivateData, need);
        return STATUS_SUCCESS;
    case DXGK_OPERATION_DISCARD_CONTENT:
        return STATUS_SUCCESS;
    default: /* transfers and physical accesses belong to memory segments; there is none */
        break;
    }
    pb_log("paging operation %u has no path\n", args->Operation);
    return STATUS_NOT_SUPPORTED;
}

/* The first packet of a submission, with those behind it linked. */
static struct pb_packet *submitted(void *private, ULONG start, ULONG end)
{
    struct pb_packet *first = NULL, **link = &first;

    while (private && end >= start && end - start >= PACKET_BYTES(pages.pfn, 0)) {
        struct pb_packet *p = (struct pb_packet *)((UCHAR *)private + start);

        if (p->magic != PB_PACKET_MAGIC)
            break;
        *link = p;
        p->next = NULL;
        link = &p->next;
        start += p->bytes;
    }
    return first;
}

NTSTATUS APIENTRY pb_patch(const HANDLE adapter, const DXGKARG_PATCH *args)
{
    struct pb_packet *p =
        submitted(args->pDmaBufferPrivateData, args->DmaBufferPrivateDataSubmissionStartOffset,
                  args->DmaBufferPrivateDataSubmissionEndOffset);

    UNREFERENCED_PARAMETER(adapter);
    if (!p || (p->op != PB_OP_COPY && p->op != PB_OP_FILL && p->op != PB_OP_RUN))
        return STATUS_SUCCESS;
    for (ULONG i = 0; i < args->PatchLocationListSubmissionLength; i++) {
        const D3DDDI_PATCHLOCATIONLIST *entry =
            &args->pPatchLocationList[args->PatchLocationListSubmissionStart + i];

        ULONG address = address_of(&args->pAllocationList[entry->AllocationIndex]);

        if (p->op == PB_OP_RUN)
            p->run.use[entry->DriverId].address = address;
        else if (entry->DriverId == DXGK_PRESENT_DESTINATION_INDEX)
            p->copy.dst.address = address;
        else
            p->copy.src.address = address;
    }
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY pb_submit_command(const HANDLE adapter, const DXGKARG_SUBMITCOMMAND *args)
{
    static struct pb_packet empty = {.magic = PB_PACKET_MAGIC, .op = PB_OP_NONE};
    struct pb_adapter *pb = adapter;
    struct pb_packet *p =
        submitted(args->pDmaBufferPrivateData, args->DmaBufferPrivateDataSubmissionStartOffset,
                  args->DmaBufferPrivateDataSubmissionEndOffset);

    /* A buffer without a packet, or one Windows wants skipped, still completes its fence. */
    if (!p || args->Flags.NullRendering)
        p = &empty;
    return pb_engine_push(pb, p, args->SubmissionFenceId);
}
