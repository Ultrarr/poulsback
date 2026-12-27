/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* pbsys.dll: the built poulsback.sys, named by the environment's PB_SYS, on the model of the SGX. For
 * the tests of the Direct3D 9 driver, whose stand-in for dxgkrnl loads it in place of
 * ../../sgx/test's pbsgx.dll and calls it from one thread. */
#include "kernel.h"

char *__cdecl getenv(const char *);
int __cdecl sscanf(const char *, const char *, ...);
int __cdecl fflush(void *);
ULONG __cdecl model_read(const volatile void *);
void __cdecl model_write(ULONG, volatile void *);
void *__cdecl model_start(void(__cdecl *)(void));
unsigned __cdecl model_stop(void);
void __cdecl model_fail(unsigned unit, int fault);

#define EXPECT(x)                                                                                  \
    do {                                                                                           \
        if (!(x)) {                                                                                \
            printf("sgx_host.c:%d: %s\n", __LINE__, #x);                                           \
            fflush(NULL);                                                                          \
            exit(3);                                                                               \
        }                                                                                          \
    } while (0)

static HANDLE device;
static ULONG jobs, fence;
static struct surface {
    HANDLE allocation;
    ULONG first, pages; /* in the segment */
    ULONG memory;       /* what is mapped there, or 0 */
} surfaces[256];        /* by the allocation's handle */
/* SGX_FAIL in the environment, "unit fault job": that unit hangs or faults at that job. */
static unsigned fail_unit, fail_fault, fail_job;
/* The allocation's memory now, and its size. */
static char *(__cdecl *memory_of)(unsigned handle, unsigned *bytes);

/* ---- Submissions: each keeps its private data until its fence ---- */
#define RING 64u
static struct {
    UCHAR dma[256], private[PB_PRIVATE_BYTES];
} ring[RING];

static void wait_for(ULONG value)
{
    while (event_count < (LONG)value) {
        LONG at = event_count;
        const DXGKARGCB_NOTIFY_INTERRUPT_DATA *e = next_event(at);

        EXPECT(e->InterruptType == DXGK_INTERRUPT_DMA_COMPLETED);
    }
    if (value) /* fences count from 1, and come in order */
        EXPECT(events[(value - 1) % KERNEL_EVENTS].DmaCompleted.SubmissionFenceId == value);
}

static ULONG slot(void)
{
    if (fence >= RING)
        wait_for(fence - RING + 1);
    return fence % RING;
}

static void submit(ULONG at, const void *end)
{
    DXGKARG_SUBMITCOMMAND args = {.pDmaBufferPrivateData = ring[at].private,
                                  .DmaBufferPrivateDataSubmissionEndOffset =
                                      (UCHAR *)end - ring[at].private,
                                  .SubmissionFenceId = ++fence};

    EXPECT(ddi.DxgkDdiSubmitCommand(adapter, &args) == STATUS_SUCCESS);
}

/* ---- Allocations ---- */
static void aperture(struct surface *s, ULONG memory)
{
    static struct {
        MDL mdl;
        PFN_NUMBER pfn[8192];
    } list;
    DXGKARG_BUILDPAGINGBUFFER args = {0};
    NTSTATUS status;

    EXPECT(s->pages <= ARRAYSIZE(list.pfn));
    for (ULONG i = 0; i < s->pages; i++)
        list.pfn[i] = (memory >> PAGE_SHIFT) + i;
    if (memory) {
        args.Operation = DXGK_OPERATION_MAP_APERTURE_SEGMENT;
        args.MapApertureSegment.SegmentId = 1;
        args.MapApertureSegment.OffsetInPages = s->first;
        args.MapApertureSegment.NumberOfPages = s->pages;
        args.MapApertureSegment.pMdl = &list.mdl;
    } else {
        args.Operation = DXGK_OPERATION_UNMAP_APERTURE_SEGMENT;
        args.UnmapApertureSegment.SegmentId = 1;
        args.UnmapApertureSegment.OffsetInPages = s->first;
        args.UnmapApertureSegment.NumberOfPages = s->pages;
    }
    do {
        ULONG at = slot();

        args.pDmaBuffer = ring[at].dma;
        args.DmaSize = sizeof(ring[at].dma);
        args.pDmaBufferPrivateData = ring[at].private;
        args.DmaBufferPrivateDataSize = sizeof(ring[at].private);
        status = ddi.DxgkDdiBuildPagingBuffer(adapter, &args);
        submit(at, args.pDmaBufferPrivateData);
    } while (status == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER);
    EXPECT(status == STATUS_SUCCESS);
    s->memory = memory;
}

/* The first gap of the segment, whose size is 248 MiB. */
static ULONG gap(ULONG pages)
{
    ULONG at = 0;

    for (ULONG i = 0; i < ARRAYSIZE(surfaces); i++)
        if (surfaces[i].allocation && at < surfaces[i].first + surfaces[i].pages &&
            surfaces[i].first < at + pages) {
            at = surfaces[i].first + surfaces[i].pages;
            i = ~0u;
        }
    EXPECT(at + pages <= 248u << 8);
    return at;
}

static struct surface *find(ULONG handle)
{
    struct surface *s = &surfaces[handle];
    unsigned bytes;

    EXPECT(handle < ARRAYSIZE(surfaces));
    if (!s->allocation && memory_of(handle, &bytes)) {
        struct pbwddm_allocation desc = {.magic = PBWDDM_MAGIC,
                                         .version = PBWDDM_VERSION,
                                         .kind = PBWDDM_ALLOCATION_SURFACE,
                                         .width = 1,
                                         .height = 1,
                                         .pitch = PBWDDM_PITCH_ALIGN,
                                         .size = bytes,
                                         .flags = PBWDDM_ALLOCATION_CACHED_FLAG};
        DXGK_ALLOCATIONINFO info = {.pPrivateDriverData = &desc,
                                    .PrivateDriverDataSize = sizeof(desc)};
        DXGKARG_CREATEALLOCATION create = {.NumAllocations = 1, .pAllocationInfo = &info};

        EXPECT(ddi.DxgkDdiCreateAllocation(adapter, &create) == STATUS_SUCCESS);
        s->pages = bytes >> PAGE_SHIFT;
        s->first = gap(s->pages);
        s->allocation = info.hAllocation;
    }
    return s;
}

static void *data_of(ULONG handle)
{
    return find(handle)->allocation;
}

/* ---- What the stand-in for dxgkrnl calls ---- */
void __cdecl host_escape(struct pbwddm_escape *request,
                         char *(__cdecl *memory)(unsigned, unsigned *))
{
    DXGKARG_ESCAPE args = {.pPrivateDriverData = request, .PrivateDriverDataSize = request->size};

    memory_of = memory;
    if (!device) {
        static const struct kernel_model model = {model_read, model_write, model_start};
        const char *failure = getenv("SGX_FAIL"), *path = getenv("PB_SYS");
        DXGKARG_CREATEDEVICE create = {0};

        if (failure)
            EXPECT(sscanf(failure, "%u %u %u", &fail_unit, &fail_fault, &fail_job) == 3);
        kernel_start(path ? path : "poulsback.sys");
        firmware(1024, 768);
        kernel_model(&model);
        handle_data = data_of;
        EXPECT(start());
        EXPECT(ddi.DxgkDdiCreateDevice(adapter, &create) == STATUS_SUCCESS);
        device = create.hDevice;
    }
    args.hDevice = device;
    EXPECT(ddi.DxgkDdiEscape(adapter, &args) == STATUS_SUCCESS);
}

void __cdecl host_run(const struct pbwddm_command *command, const unsigned *handles, unsigned count)
{
    static DXGK_ALLOCATIONLIST list[PB_USES];
    static D3DDDI_PATCHLOCATIONLIST patches[PB_USES];
    BOOLEAN known = jobs & 1; /* then Windows does not patch */
    DXGKARG_RENDER args = {.pCommand = command,
                           .CommandLength = sizeof(*command),
                           .pAllocationList = list,
                           .AllocationListSize = count,
                           .pPatchLocationListOut = patches,
                           .PatchLocationListOutSize = ARRAYSIZE(patches)};
    ULONG at;

    EXPECT(count <= PB_USES);
    for (unsigned i = 0; i < count; i++) {
        struct surface *s = find(handles[i]);
        unsigned bytes;
        ULONG memory = (ULONG)memory_of(handles[i], &bytes);

        EXPECT(memory && bytes >> PAGE_SHIFT == s->pages);
        if (memory != s->memory) {
            if (s->memory)
                aperture(s, 0);
            aperture(s, memory);
        }
        RtlZeroMemory(&list[i], sizeof(list[i]));
        list[i].hDeviceSpecificAllocation = s->allocation;
        list[i].SegmentId = known;
        list[i].PhysicalAddress.LowPart = known ? (2048 + s->first) << PAGE_SHIFT : 0;
    }
    at = slot();
    args.pDmaBuffer = ring[at].dma;
    args.DmaSize = sizeof(ring[at].dma);
    args.pDmaBufferPrivateData = ring[at].private;
    args.DmaBufferPrivateDataSize = sizeof(ring[at].private);
    EXPECT(ddi.DxgkDdiRender(device, &args) == STATUS_SUCCESS);
    if (!known) {
        DXGKARG_PATCH patch = {.pDmaBufferPrivateData = ring[at].private,
                               .DmaBufferPrivateDataSubmissionEndOffset =
                                   (UCHAR *)args.pDmaBufferPrivateData - ring[at].private,
                               .pAllocationList = list,
                               .AllocationListSize = count,
                               .pPatchLocationList = patches,
                               .PatchLocationListSubmissionLength =
                                   args.pPatchLocationListOut - patches};

        for (unsigned i = 0; i < count; i++) {
            list[i].SegmentId = 1;
            list[i].PhysicalAddress.LowPart = (2048 + surfaces[handles[i]].first) << PAGE_SHIFT;
        }
        EXPECT(ddi.DxgkDdiPatch(adapter, &patch) == STATUS_SUCCESS);
    }
    if (++jobs == fail_job)
        model_fail(fail_unit, fail_fault);
    submit(at, args.pDmaBufferPrivateData);
}

void __cdecl host_wait(void)
{
    wait_for(fence);
}

/* The allocation goes. */
void __cdecl host_forget(unsigned handle)
{
    struct surface *s = &surfaces[handle];
    DXGKARG_DESTROYALLOCATION destroy = {.NumAllocations = 1, .pAllocationList = &s->allocation};

    if (!s->allocation)
        return;
    if (s->memory)
        aperture(s, 0);
    wait_for(fence);
    EXPECT(ddi.DxgkDdiDestroyAllocation(adapter, &destroy) == STATUS_SUCCESS);
    s->allocation = NULL;
}

void __cdecl host_end(void)
{
    unsigned errors;

    if (!device)
        return;
    wait_for(fence);
    EXPECT(ddi.DxgkDdiDestroyDevice(device) == STATUS_SUCCESS);
    device = NULL;
    EXPECT(ddi.DxgkDdiStopDevice(adapter) == STATUS_SUCCESS);
    EXPECT(ddi.DxgkDdiRemoveDevice(adapter) == STATUS_SUCCESS);
    errors = model_stop();
    printf("SGX behind the miniport: %lu jobs, %lu fences, %u errors in the model, %ld blocks "
           "left, %d of %d checks failed\n",
           jobs, fence, errors, pool_blocks, failures, checks);
    fflush(NULL);
    EXPECT(!failures && !errors == !fail_unit && (fail_unit || pool_blocks == 1)); /* scratch */
}
