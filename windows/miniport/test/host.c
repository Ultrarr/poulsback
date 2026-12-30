/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* Calls the driver's DDIs in the order Windows does, on a chip without an SGX.
 * usage: host.exe poulsback.sys */
#include "kernel.h"

#define PAGES 8192u
static UCHAR *memory; /* PAGES pages behind the test's surfaces */
static ULONG scratch; /* the GTT entry of a place without memory */

/* ---- A VidPN of one path ---- */

struct mode_set {
    ULONG count, pinned; /* pinned: mode number, from 1 */
    D3DKMDT_VIDPN_SOURCE_MODE source[8];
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

/* The panel's own mode, whatever the firmware showed. */
static void check_panel(void)
{
    static const ULONG want[][2] = {
        {0x2020, STOLEN_PA + (8 << 20) - (256 << 10) + 1},
        {0x6018, 0xd8021203},
        {0x61000, 0x0701063f}, /* what the video BIOS of a VAIO P sets for the panel's own mode */
        {0x61004, 0x0701063f},
        {0x61008, 0x06a0065f},
        {0x6100c, 0x030902ff},
        {0x61010, 0x030902ff},
        {0x61014, 0x03010300},
        {0x6101c, 0x063f02ff},
        {0x61180, 0xc0300300},
        {0x61204, 1},
        {0x61230, 8},
        {0x61254, 0x3d093d08},
        {0x71190, 0x02ff063f},
        {0x71400, 0xa1c4008e},
        {0x71414, 0x400},
    };

    for (ULONG i = 0; i < ARRAYSIZE(want); i++)
        if (regs[want[i][0] / 4] != want[i][1]) {
            printf("register 0x%05lx is 0x%08lx\n", want[i][0], regs[want[i][0] / 4]);
            CHECK(FALSE);
        }
    CHECK(regs[0x71008 / 4] & 0x80000000);
}

static void test_brightness(void)
{
    static const GUID guid = {
        0xfde5bba4, 0xb3f9, 0x46fb, {0xbd, 0xaa, 0x07, 0x28, 0xce, 0x31, 0x00, 0xb4}};
    DXGK_BRIGHTNESS_INTERFACE light = {0};
    QUERY_INTERFACE query = {
        .InterfaceType = &guid, .Size = sizeof(light), .Version = 1, .Interface = (void *)&light};
    UCHAR levels[256], count = 0, now = 0;

    CHECK(ddi.DxgkDdiQueryInterface(adapter, &query) == STATUS_SUCCESS);
    CHECK(light.GetPossibleBrightness(light.Context, sizeof(levels), &count, levels) ==
              STATUS_SUCCESS &&
          count > 2 && levels[count - 1] == 100);
    for (ULONG i = 0; i < count; i++) {
        CHECK(light.SetBrightness(light.Context, levels[i]) == STATUS_SUCCESS);
        CHECK(light.GetBrightness(light.Context, &now) == STATUS_SUCCESS && now == levels[i]);
        CHECK(regs[0x61254 / 4] >> 16 == 0x3d09 && (regs[0x61254 / 4] & 0xffff));
    }
    CHECK(regs[0x61254 / 4] == 0x3d093d08);
    CHECK(light.SetBrightness(light.Context, 101) != STATUS_SUCCESS);
    query.Version = 2;
    CHECK(ddi.DxgkDdiQueryInterface(adapter, &query) == STATUS_NOT_SUPPORTED);
}

static void test_firmware(void)
{
    static const ULONG modes[][2] = {{W, H}, {640, 480}, {1024, 768}};

    CHECK(!armed && !sgx_permission); /* the entry used the permissions up */
    for (ULONG i = 0; i < ARRAYSIZE(modes); i++) {
        firmware(modes[i][0], modes[i][1]);
        CHECK(start());
        check_panel();
        CHECK(ddi.DxgkDdiSetPowerState(adapter, DISPLAY_ADAPTER_HW_ID, PowerDeviceD3,
                                       PowerActionSleep) == STATUS_SUCCESS);
        CHECK(!(regs[0x61204 / 4] & 1) && !(regs[0x71008 / 4] & 0x80000000));
        RtlZeroMemory(regs, sizeof(regs));
        CHECK(ddi.DxgkDdiSetPowerState(adapter, DISPLAY_ADAPTER_HW_ID, PowerDeviceD0,
                                       PowerActionNone) == STATUS_SUCCESS);
        regs[0x61254 / 4] |= 0x3d090000; /* the ACPI firmware's part */
        check_panel();
        test_brightness();
        CHECK(ddi.DxgkDdiStopDevice(adapter) == STATUS_SUCCESS);
        CHECK(regs[0x71400 / 4] == 0x21c4008e && !(regs[0x71180 / 4] & 0x80000000));
        CHECK((regs[0x61204 / 4] & 1) && (regs[0x71008 / 4] & 0x80000000));
    }
    firmware(W, H);
    regs[0x71008 / 4] = 0;
    CHECK(!start());
    firmware(1366, 700); /* no panel of ours has this sync */
    regs[0x61008 / 4] = 0;
    CHECK(!start());
    CHECK(regs[0x61204 / 4] == 1 && regs[0x71008 / 4] == 0xc0000000);

    /* The next boot after a crash: no permission, no change of the hardware. */
    sgx_permission = 1;
    kernel_entry();
    CHECK(sgx_permission); /* a refused start is no trial of the SGX */
    firmware(W, H);
    CHECK(!start());
    CHECK(regs[0x61204 / 4] == 1 && regs[0x71400 / 4] == 0xa1c4008e);
    CHECK(log_strings == 3); /* this load's two messages and the end, nothing of the last start */
    armed = 2;
    kernel_entry();
    CHECK(armed == 2 && !sgx_permission);
    sgx_permission = 2; /* the tests below load the driver again */
    kernel_entry();
    CHECK(sgx_permission == 2 && !video_permission);
}

static void test_start(void)
{
    DXGK_CHILD_DESCRIPTOR child[2] = {0};
    DXGK_DRIVERCAPS caps;
    struct pbwddm_adapter a;
    DXGK_SEGMENTDESCRIPTOR segment;
    DXGK_QUERYSEGMENTOUT query = {0};
    DXGKARG_QUERYADAPTERINFO args = {DXGKQAITYPE_DRIVERCAPS, NULL, 0, &caps, sizeof(caps)};

    firmware(1024, 768);
    CHECK(start());
    check_panel();
    CHECK(gtt[0] == (STOLEN_PA | 9));
    scratch = gtt[2047];
    CHECK((scratch & 0xfff) == 9 && scratch > 9 && gtt[65535] == scratch);
    CHECK(!(regs[0x71180 / 4] & 0x80000000) && !regs[0x20a0 / 4]);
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
    CHECK(vidpn.source->count == 8 && vidpn.target->count == 1);
    CHECK(vidpn.source->source[0].Format.Graphics.PrimSurfSize.cx == W);
    CHECK(vidpn.source->source[0].Format.Graphics.Stride == W * 4);
    CHECK(vidpn.target->target[0].VideoSignalInfo.ActiveSize.cy == H);
    CHECK(vidpn.source->source[4].Format.Graphics.PrimSurfSize.cy == 600);
    CHECK(vidpn.path.ContentTransformation.ScalingSupport.Identity);
    CHECK(vidpn.path.ContentTransformation.ScalingSupport.AspectRatioCenteredMax);
    CHECK(vidpn.path.ContentTransformation.RotationSupport.Identity);
    /* A pinned set and the pivot's set stay as they are. */
    kept = vidpn.source;
    kept->pinned = 1;
    enumerate(D3DKMDT_EPT_NOPIVOT);
    CHECK(vidpn.source == kept && supported());
    CHECK(!vidpn.path.ContentTransformation.ScalingSupport.AspectRatioCenteredMax);
    kept->pinned = 5; /* a smaller picture is never unscaled */
    enumerate(D3DKMDT_EPT_NOPIVOT);
    CHECK(vidpn.source == kept && supported());
    CHECK(vidpn.path.ContentTransformation.ScalingSupport.AspectRatioCenteredMax &&
          vidpn.path.ContentTransformation.ScalingSupport.Stretched &&
          !vidpn.path.ContentTransformation.ScalingSupport.Identity);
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

/* The timing around a 4:3 picture is the firmware's around its own. */
static void check_smaller(ULONG w, ULONG h, BOOLEAN stretched)
{
    CHECK(regs[0x61000 / 4] == (stretched ? 0x0701063f : 0x070103ff));
    CHECK(regs[0x61004 / 4] == (stretched ? 0x0701063f : 0x05e1051f));
    CHECK(regs[0x61008 / 4] == (stretched ? 0x06a0065f : 0x0580053f));
    CHECK(regs[0x6100c / 4] == 0x030902ff && regs[0x61014 / 4] == 0x03010300);
    CHECK(regs[0x61180 / 4] == (stretched ? 0xc0300300 : 0xc0308300));
    CHECK(regs[0x61230 / 4] == 0x80000668);
    CHECK(regs[0x6101c / 4] == ((w - 1) << 16 | (h - 1)));
    CHECK(regs[0x71190 / 4] == ((h - 1) << 16 | (w - 1)));
    CHECK((regs[0x61204 / 4] & 1) && (regs[0x71008 / 4] & 0x80000000));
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

static ULONG adapter_flags(void)
{
    struct pbwddm_adapter a = {0};
    DXGKARG_QUERYADAPTERINFO args = {DXGKQAITYPE_UMDRIVERPRIVATE, NULL, 0, &a, sizeof(a)};

    CHECK(ddi.DxgkDdiQueryAdapterInfo(adapter, &args) == STATUS_SUCCESS);
    return a.flags;
}

static void test_render(void)
{
    struct pbwddm_command command = {
        PBWDDM_MAGIC, PBWDDM_VERSION, PBWDDM_COMMAND_NONE, sizeof(command), 0, {0}};
    DXGKARG_RENDER args = {.pCommand = &command,
                           .CommandLength = sizeof(command),
                           .pDmaBuffer = dma,
                           .DmaSize = sizeof(dma),
                           .pDmaBufferPrivateData = private,
                           .DmaBufferPrivateDataSize = sizeof(private)};
    DXGKARG_CREATEDEVICE device = {0};

    CHECK(ddi.DxgkDdiCreateDevice(adapter, &device) == STATUS_SUCCESS);
    CHECK(ddi.DxgkDdiRender(device.hDevice, &args) == STATUS_SUCCESS && args.pDmaBuffer != dma);
    submit(args.pDmaBufferPrivateData);
    command.op = 77;
    CHECK(ddi.DxgkDdiRender(device.hDevice, &args) == STATUS_INVALID_USER_BUFFER);
    command.op = PBWDDM_COMMAND_RUN; /* only for the SGX */
    CHECK(ddi.DxgkDdiRender(device.hDevice, &args) ==
          (adapter_flags() ? STATUS_SUCCESS : STATUS_INVALID_USER_BUFFER));
    CHECK(ddi.DxgkDdiDestroyDevice(device.hDevice) == STATUS_SUCCESS);
    args.CommandLength = 4;
    CHECK(ddi.DxgkDdiRender(NULL, &args) == STATUS_INVALID_USER_BUFFER);
}

struct surface {
    HANDLE handle;
    ULONG first, pages, pitch; /* first: page of the segment, and of memory */
};

/* A page of the segment shows the page frame that mirrors it, so that runs are not contiguous. */
static ULONG backing(const struct surface *s, ULONG i)
{
    return ((ULONG)memory >> PAGE_SHIFT) + s->first + (s->pages - 1 - i);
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
        /* Windows puts several operations into one buffer. */
        DXGKARG_BUILDPAGINGBUFFER before = {.Operation = DXGK_OPERATION_UNMAP_APERTURE_SEGMENT,
                                            .pDmaBuffer = dma,
                                            .DmaSize = sizeof(dma),
                                            .pDmaBufferPrivateData = private,
                                            .DmaBufferPrivateDataSize = sizeof(private)};

        before.UnmapApertureSegment.SegmentId = 1;
        before.UnmapApertureSegment.OffsetInPages = s->first + args.MultipassOffset;
        before.UnmapApertureSegment.NumberOfPages = 1;
        CHECK(ddi.DxgkDdiBuildPagingBuffer(adapter, &before) == STATUS_SUCCESS);
        args.pDmaBuffer = before.pDmaBuffer;
        args.DmaSize = sizeof(dma) - 8;
        args.pDmaBufferPrivateData = before.pDmaBufferPrivateData;
        args.DmaBufferPrivateDataSize = 2048; /* less than one surface needs */
        status = ddi.DxgkDdiBuildPagingBuffer(adapter, &args);
        CHECK(args.pDmaBuffer != before.pDmaBuffer);
        submit(args.pDmaBufferPrivateData);
        passes++;
    } while (status == STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER && passes < 100);
    CHECK(status == STATUS_SUCCESS && (passes > 1) == (map && s->pages > 510));
    for (ULONG i = 0; i < s->pages; i++)
        CHECK(gtt[2048 + s->first + i] == (map ? backing(s, i) << PAGE_SHIFT | 9 : scratch));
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

    return (ULONG *)((backing(s, at >> PAGE_SHIFT) << PAGE_SHIFT) + (at & (PAGE_SIZE - 1)));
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

    DXGK_ALLOCATIONLIST list[3] = {0};
    DXGKARG_PRESENT flip = {.pAllocationList = list, .Flags.Flip = 1};

    /* A flip by registers comes without a DMA buffer. */
    list[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation = screen.handle;
    CHECK(ddi.DxgkDdiPresent(NULL, &flip) == STATUS_SUCCESS);
    log_quiet = 1;
    list[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation = shadow.handle;
    CHECK(ddi.DxgkDdiPresent(NULL, &flip) == STATUS_INVALID_PARAMETER);
    log_quiet = 0;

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

/* A game's mode and back while the source is on, with the desktop's surface as a stand-in. */
static void test_smaller(void)
{
    DXGKARG_COMMITVIDPN commit = {.hFunctionalVidPn = (void *)&vidpn};
    DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH update = {0};
    DXGKARG_SETVIDPNSOURCEADDRESS address = {
        .PrimarySegment = 1, .hAllocation = screen.handle, .PrimaryAddress.LowPart = 0xb00000};
    DXGKARG_GETSCANLINE line = {0};
    struct mode_set *modes = vidpn.source;

    vidpn.path.ContentTransformation.Scaling = D3DKMDT_VPPS_ASPECTRATIOCENTEREDMAX;
    for (ULONG i = 3; i <= 7; i += 2) { /* the 32-bit mode of each size */
        const D3DKMDT_2DREGION *size = &modes->source[i - 1].Format.Graphics.PrimSurfSize;

        modes->pinned = i;
        CHECK(supported() && ddi.DxgkDdiCommitVidPn(adapter, &commit) == STATUS_SUCCESS);
        check_smaller(size->cx, size->cy, FALSE);
        CHECK(!(regs[0x71180 / 4] & 0x80000000)); /* until there is a surface */
        CHECK(ddi.DxgkDdiSetVidPnSourceAddress(adapter, &address) == STATUS_SUCCESS);
        CHECK(regs[0x71180 / 4] & 0x80000000 && regs[0x71184 / 4] == 0xb00000);
        vblank(TRUE, 0xb00000);
        regs[0x71000 / 4] = 384;
        CHECK(ddi.DxgkDdiGetScanLine(adapter, &line) == STATUS_SUCCESS);
        CHECK(line.ScanLine == size->cy / 2 && !line.InVerticalBlank);
        regs[0x71000 / 4] = 0;
    }
    /* Another shape of the same picture needs no new surface. */
    update.VidPnPresentPathInfo = vidpn.path;
    update.VidPnPresentPathInfo.ContentTransformation.Scaling = D3DKMDT_VPPS_STRETCHED;
    CHECK(ddi.DxgkDdiUpdateActiveVidPnPresentPath(adapter, &update) == STATUS_SUCCESS);
    check_smaller(640, 480, TRUE);
    CHECK(regs[0x71180 / 4] & 0x80000000);
    /* The mode outlives a sleep. */
    CHECK(ddi.DxgkDdiSetPowerState(adapter, DISPLAY_ADAPTER_HW_ID, PowerDeviceD3,
                                   PowerActionSleep) == STATUS_SUCCESS);
    CHECK(ddi.DxgkDdiSetPowerState(adapter, DISPLAY_ADAPTER_HW_ID, PowerDeviceD0,
                                   PowerActionNone) == STATUS_SUCCESS);
    check_smaller(640, 480, TRUE);
    vidpn.path.ContentTransformation.Scaling = D3DKMDT_VPPS_IDENTITY;
    CHECK(!supported());
    CHECK(ddi.DxgkDdiCommitVidPn(adapter, &commit) == STATUS_GRAPHICS_VIDPN_MODALITY_NOT_SUPPORTED);
    modes->pinned = 1;
    CHECK(ddi.DxgkDdiCommitVidPn(adapter, &commit) == STATUS_SUCCESS);
    check_panel();
}

static void test_timeout(void)
{
    DXGKARG_SUBMITCOMMAND args = {.Flags.NullRendering = 1};
    DXGKARG_PREEMPTCOMMAND preempt = {.PreemptionFenceId = 700};
    DXGKARG_COMMITVIDPN commit = {.hFunctionalVidPn = (void *)&vidpn};
    LONG at = event_count;

    CHECK(ddi.DxgkDdiPreemptCommand(adapter, &preempt) == STATUS_SUCCESS);
    CHECK(next_event(at)->InterruptType == DXGK_INTERRUPT_DMA_PREEMPTED);
    CHECK(events[at].DmaPreempted.PreemptionFenceId == 700);
    CHECK(events[at].DmaPreempted.LastCompletedFenceId == fence);

    /* A stop in a smaller mode leaves what the next start reads. */
    vidpn.path.ContentTransformation.Scaling = D3DKMDT_VPPS_ASPECTRATIOCENTEREDMAX;
    vidpn.source->pinned = 5;
    CHECK(ddi.DxgkDdiCommitVidPn(adapter, &commit) == STATUS_SUCCESS);
    CHECK(ddi.DxgkDdiStopDevice(adapter) == STATUS_SUCCESS);
    test_hang = 2;
    CHECK(start());
    check_panel();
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

static volatile LONG early; /* stores to the core with its interrupt on while it wakes */
static BOOLEAN waking;
static void __cdecl wake_write(ULONG value, volatile void *at)
{
    if (waking && regs[0x20a0 / 4] & 1u << 18)
        early++;
    model_write(value, at);
}

static const struct kernel_model model = {model_read, wake_write, model_start};

/* blit.c */
typedef void __cdecl send_request(void *data, unsigned bytes);
unsigned __cdecl blit_open(send_request *send, unsigned event, unsigned *context, unsigned *buffer);
int __cdecl blit_submit(send_request *send, unsigned context, unsigned buffer, unsigned word);

static HANDLE client;
static void __cdecl send(void *data, unsigned bytes)
{
    DXGKARG_ESCAPE args = {
        .hDevice = client, .pPrivateDriverData = data, .PrivateDriverDataSize = bytes};

    CHECK(ddi.DxgkDdiEscape(adapter, &args) == STATUS_SUCCESS);
}

/* Windows waits two seconds for a job and then resets the driver. So a hang that the engine recovers
 * from ends sooner. One that costs the core is not reported at all, and that reset tells Windows. */
static void test_loss(void)
{
    struct pbwddm_command command = {
        PBWDDM_MAGIC, PBWDDM_VERSION, PBWDDM_COMMAND_RUN, sizeof(command), 0, {0}};
    DXGKARG_CREATEDEVICE device = {0};
    HANDLE event = CreateEventA(NULL, FALSE, FALSE, NULL);
    unsigned context, buffer;
    volatile LONG *outcome;

    sgx_permission = 2;
    firmware(1024, 768);
    kernel_model(&model);
    CHECK(ddi.DxgkDdiAddDevice(NULL, &adapter) == STATUS_SUCCESS && start());
    for (ULONG loss = 1; loss <= 6; loss++) { /* the sixth in a minute is the last */
        DXGKARG_RENDER render = {.pCommand = &command,
                                 .CommandLength = sizeof(command),
                                 .pDmaBuffer = dma,
                                 .DmaSize = sizeof(dma),
                                 .pDmaBufferPrivateData = private,
                                 .DmaBufferPrivateDataSize = sizeof(private)};
        DXGKARG_SUBMITCOMMAND args = {.pDmaBufferPrivateData = private,
                                      .SubmissionFenceId = ++fence};
        LONG at = event_count;
        ULONG ms = 0;

        if (loss == 4)
            counter_jump = 60; /* as Windows once does; the losses stay in one minute */
        CHECK(ddi.DxgkDdiCreateDevice(adapter, &device) == STATUS_SUCCESS);
        client = device.hDevice;
        outcome = (LONG *)blit_open(send, (unsigned)event, &context, &buffer);
        CHECK(!!outcome);
        if (!outcome)
            return;
        command.job = blit_submit(send, context, buffer, 1);
        CHECK((LONG)command.job > 0);
        CHECK(ddi.DxgkDdiRender(client, &render) == STATUS_SUCCESS);
        args.DmaBufferPrivateDataSubmissionEndOffset =
            (UCHAR *)render.pDmaBufferPrivateData - private;
        model_fail(3, FALSE);
        CHECK(ddi.DxgkDdiSubmitCommand(adapter, &args) == STATUS_SUCCESS);
        for (; !outcome[1] && ms < 5000; ms += 10)
            Sleep(10);
        CHECK(outcome[1] == -5 && ms < 1900);
        if (loss == 6) {
            Sleep(300);
            CHECK(event_count == at && !adapter_flags());
            CHECK(ddi.DxgkDdiResetFromTimeout(adapter) == STATUS_SUCCESS);
            CHECK(ddi.DxgkDdiRestartFromTimeout(adapter) == STATUS_SUCCESS);
            CHECK(sgx_permission == SGX_DELETED);
        }
        CHECK(next_event(at)->DmaCompleted.SubmissionFenceId == fence);
        CHECK(ddi.DxgkDdiDestroyDevice(client) == STATUS_SUCCESS);
    }
    submit(private); /* what needs no SGX goes on */
    CHECK(ddi.DxgkDdiStopDevice(adapter) == STATUS_SUCCESS);
    CHECK(model_stop() == 6); /* the hangs */
}

/* The core's interrupt and permission around a sleep and a timeout. */
static void test_sgx(void)
{
    LONG before;

    test_hang = 0;
    firmware(1024, 768);
    kernel_model(&model);
    CHECK(start());
    CHECK(adapter_flags() == PBWDDM_ADAPTER_SGX && (regs[0x20a0 / 4] & 1u << 18));
    test_render(); /* now a client's */

    /* The source is masked from the sleep until the core has woken. Then a line that stays up fires
     * again and again. */
    CHECK(ddi.DxgkDdiSetPowerState(adapter, DISPLAY_ADAPTER_HW_ID, PowerDeviceD3,
                                   PowerActionSleep) == STATUS_SUCCESS);
    waking = TRUE;
    CHECK(ddi.DxgkDdiSetPowerState(adapter, DISPLAY_ADAPTER_HW_ID, PowerDeviceD0,
                                   PowerActionNone) == STATUS_SUCCESS);
    waking = FALSE;
    CHECK(!early);
    before = sgx_interrupts;
    sgx_line = 1;
    SetEvent(irq_signal);
    Sleep(20);
    CHECK(sgx_interrupts > before);
    sgx_line = 0;
    Sleep(20);
    CHECK(regs[0x20a0 / 4] & 1u << 18);

    /* The permission is off while a timeout is in doubt; a trial's does not grow. */
    sgx_permission = 2;
    CHECK(ddi.DxgkDdiResetFromTimeout(adapter) == STATUS_SUCCESS && !sgx_permission);
    CHECK(ddi.DxgkDdiRestartFromTimeout(adapter) == STATUS_SUCCESS && sgx_permission == 2);
    sgx_permission = 0;
    CHECK(ddi.DxgkDdiResetFromTimeout(adapter) == STATUS_SUCCESS);
    CHECK(ddi.DxgkDdiRestartFromTimeout(adapter) == STATUS_SUCCESS && !sgx_permission);
    CHECK(ddi.DxgkDdiStopDevice(adapter) == STATUS_SUCCESS);
    CHECK(!model_stop());
}

/* The decoder's trial start, its interrupt and flag around a sleep, and the next start without it.
 * Its jobs are ../../sgx/test's. */
static void test_video(void)
{
    sgx_permission = 2;
    video_permission = 1;
    kernel_entry();
    CHECK(!video_permission);
    firmware(1024, 768);
    kernel_model(&model);
    CHECK(ddi.DxgkDdiAddDevice(NULL, &adapter) == STATUS_SUCCESS && start());
    CHECK(adapter_flags() == (PBWDDM_ADAPTER_SGX | PBWDDM_ADAPTER_VIDEO));
    CHECK(regs[0x20a0 / 4] & 1u << 19 && !(regs[0x20a8 / 4] & 1u << 19));
    CHECK(ddi.DxgkDdiSetPowerState(adapter, DISPLAY_ADAPTER_HW_ID, PowerDeviceD3,
                                   PowerActionSleep) == STATUS_SUCCESS);
    CHECK(!(regs[0x20a0 / 4] & 1u << 19));
    CHECK(ddi.DxgkDdiSetPowerState(adapter, DISPLAY_ADAPTER_HW_ID, PowerDeviceD0,
                                   PowerActionNone) == STATUS_SUCCESS);
    CHECK(adapter_flags() == (PBWDDM_ADAPTER_SGX | PBWDDM_ADAPTER_VIDEO));
    CHECK(regs[0x20a0 / 4] & 1u << 19);
    /* It comes with nothing to serve, and the source opens again. */
    InterlockedOr((volatile LONG *)&regs[0x20a4 / 4], 1 << 19);
    SetEvent(irq_signal);
    Sleep(20);
    CHECK(!(regs[0x20a4 / 4] & 1u << 19) && (regs[0x20a0 / 4] & 1u << 19));
    CHECK(ddi.DxgkDdiStopDevice(adapter) == STATUS_SUCCESS);
    CHECK(!model_stop() && !(regs[0x20a0 / 4] & 1u << 19));

    kernel_entry();
    firmware(1024, 768);
    kernel_model(&model);
    CHECK(start() && adapter_flags() == PBWDDM_ADAPTER_SGX);
    CHECK(ddi.DxgkDdiStopDevice(adapter) == STATUS_SUCCESS && !model_stop());
    CHECK(ddi.DxgkDdiRemoveDevice(adapter) == STATUS_SUCCESS);
}

int __cdecl main(int argc, char **argv)
{
    HANDLE handles[2];
    DXGKARG_DESTROYALLOCATION destroy = {.NumAllocations = 2, .pAllocationList = handles};

    if (argc != 2)
        return 2;
    memory = VirtualAlloc(NULL, PAGES << PAGE_SHIFT, 0x3000, 4);
    vidpn_interface = cb_vidpn;
    kernel_start(argv[1]);
    test_firmware();
    test_start();
    test_modes();
    test_render();
    test_present();
    test_refusals();
    test_scanout();
    test_smaller();
    aperture(&shadow, FALSE);
    test_timeout();
    handles[0] = screen.handle;
    handles[1] = shadow.handle;
    CHECK(ddi.DxgkDdiDestroyAllocation(adapter, &destroy) == STATUS_SUCCESS);
    CHECK(ddi.DxgkDdiStopDevice(adapter) == STATUS_SUCCESS);
    test_sgx();
    CHECK(ddi.DxgkDdiRemoveDevice(adapter) == STATUS_SUCCESS);
    CHECK(pool_blocks == (LONG)starts + 2); /* the scratch pages, of two refused starts too */
    test_video();
    test_loss();
    printf("%d of %d checks failed\n", failures, checks);
    return !!failures;
}
