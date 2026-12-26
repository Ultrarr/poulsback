/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* Mode management: one source, the panel as the one target, and the panel's own mode. */
#include "miniport.h"

/* The panel's refresh rate as Windows lists it; the pipe keeps the firmware's clock. */
#define REFRESH_HZ 60u

static const D3DDDIFORMAT source_formats[] = {D3DDDIFMT_X8R8G8B8, D3DDDIFMT_A8R8G8B8};

static void signal_info(const struct pb_adapter *pb, D3DKMDT_VIDEO_SIGNAL_INFO *s)
{
    RtlZeroMemory(s, sizeof(*s));
    s->VideoStandard = D3DKMDT_VSS_OTHER;
    s->TotalSize.cx = pb->htotal;
    s->TotalSize.cy = pb->vtotal;
    s->ActiveSize.cx = pb->width;
    s->ActiveSize.cy = pb->height;
    s->VSyncFreq.Numerator = REFRESH_HZ;
    s->VSyncFreq.Denominator = 1;
    s->HSyncFreq.Numerator = REFRESH_HZ * pb->vtotal;
    s->HSyncFreq.Denominator = 1;
    s->PixelRate = pb->htotal * pb->vtotal * REFRESH_HZ;
    s->ScanLineOrdering = D3DDDI_VSSLO_PROGRESSIVE;
}

static BOOLEAN source_mode_ok(const struct pb_adapter *pb, const D3DKMDT_VIDPN_SOURCE_MODE *m)
{
    const D3DKMDT_GRAPHICS_RENDERING_FORMAT *g = &m->Format.Graphics;

    if (m->Type != D3DKMDT_RMT_GRAPHICS || g->PrimSurfSize.cx != pb->width ||
        g->PrimSurfSize.cy != pb->height || g->VisibleRegionSize.cx != pb->width ||
        g->VisibleRegionSize.cy != pb->height)
        return FALSE;
    for (ULONG i = 0; i < ARRAYSIZE(source_formats); i++)
        if (g->PixelFormat == source_formats[i])
            return TRUE;
    return FALSE;
}

static BOOLEAN target_mode_ok(const struct pb_adapter *pb, const D3DKMDT_VIDPN_TARGET_MODE *m)
{
    return m->VideoSignalInfo.ActiveSize.cx == pb->width &&
           m->VideoSignalInfo.ActiveSize.cy == pb->height;
}

static BOOLEAN path_ok(const D3DKMDT_VIDPN_PRESENT_PATH *path)
{
    const D3DKMDT_VIDPN_PRESENT_PATH_TRANSFORMATION *t = &path->ContentTransformation;

    return path->VidPnSourceId == PB_SOURCE && path->VidPnTargetId == PB_TARGET &&
           (t->Scaling == D3DKMDT_VPPS_IDENTITY || t->Scaling == D3DKMDT_VPPS_UNPINNED ||
            t->Scaling == D3DKMDT_VPPS_NOTSPECIFIED || t->Scaling == D3DKMDT_VPPS_UNINITIALIZED) &&
           (t->Rotation == D3DKMDT_VPPR_IDENTITY || t->Rotation == D3DKMDT_VPPR_UNPINNED ||
            t->Rotation == D3DKMDT_VPPR_NOTSPECIFIED || t->Rotation == D3DKMDT_VPPR_UNINITIALIZED);
}

/* A mode set of a VidPN and its functions. A set that does not exist yet has a zero handle. */
struct source_set {
    D3DKMDT_HVIDPNSOURCEMODESET handle;
    const DXGK_VIDPNSOURCEMODESET_INTERFACE *api;
};
struct target_set {
    D3DKMDT_HVIDPNTARGETMODESET handle;
    const DXGK_VIDPNTARGETMODESET_INTERFACE *api;
};

/* Whether a source mode is pinned, and whether the pinned one is ours. */
static NTSTATUS pinned_source(const struct pb_adapter *pb, D3DKMDT_HVIDPN vidpn,
                              const DXGK_VIDPN_INTERFACE *api, BOOLEAN *pinned, BOOLEAN *ok)
{
    const D3DKMDT_VIDPN_SOURCE_MODE *mode = NULL;
    struct source_set set = {0};
    NTSTATUS status = api->pfnAcquireSourceModeSet(vidpn, PB_SOURCE, &set.handle, &set.api);

    *pinned = FALSE;
    *ok = TRUE;
    if (!NT_SUCCESS(status))
        return status;
    if (!set.handle)
        return STATUS_SUCCESS;
    status = set.api->pfnAcquirePinnedModeInfo(set.handle, &mode);
    if (NT_SUCCESS(status) && mode) {
        *pinned = TRUE;
        *ok = source_mode_ok(pb, mode);
        set.api->pfnReleaseModeInfo(set.handle, mode);
    }
    api->pfnReleaseSourceModeSet(vidpn, set.handle);
    return NT_SUCCESS(status) ? STATUS_SUCCESS : status;
}

static NTSTATUS pinned_target(const struct pb_adapter *pb, D3DKMDT_HVIDPN vidpn,
                              const DXGK_VIDPN_INTERFACE *api, BOOLEAN *pinned, BOOLEAN *ok)
{
    const D3DKMDT_VIDPN_TARGET_MODE *mode = NULL;
    struct target_set set = {0};
    NTSTATUS status = api->pfnAcquireTargetModeSet(vidpn, PB_TARGET, &set.handle, &set.api);

    *pinned = FALSE;
    *ok = TRUE;
    if (!NT_SUCCESS(status))
        return status;
    if (!set.handle)
        return STATUS_SUCCESS;
    status = set.api->pfnAcquirePinnedModeInfo(set.handle, &mode);
    if (NT_SUCCESS(status) && mode) {
        *pinned = TRUE;
        *ok = target_mode_ok(pb, mode);
        set.api->pfnReleaseModeInfo(set.handle, mode);
    }
    api->pfnReleaseTargetModeSet(vidpn, set.handle);
    return NT_SUCCESS(status) ? STATUS_SUCCESS : status;
}

static NTSTATUS offer_source(const struct pb_adapter *pb, D3DKMDT_HVIDPN vidpn,
                             const DXGK_VIDPN_INTERFACE *api)
{
    struct source_set set;
    NTSTATUS status = api->pfnCreateNewSourceModeSet(vidpn, PB_SOURCE, &set.handle, &set.api);

    if (!NT_SUCCESS(status))
        return status;
    for (ULONG i = 0; i < ARRAYSIZE(source_formats) && NT_SUCCESS(status); i++) {
        D3DKMDT_VIDPN_SOURCE_MODE *mode;
        D3DKMDT_GRAPHICS_RENDERING_FORMAT *g;

        status = set.api->pfnCreateNewModeInfo(set.handle, &mode);
        if (!NT_SUCCESS(status))
            break;
        mode->Type = D3DKMDT_RMT_GRAPHICS; /* Windows has set the mode's id */
        g = &mode->Format.Graphics;
        g->PrimSurfSize.cx = g->VisibleRegionSize.cx = pb->width;
        g->PrimSurfSize.cy = g->VisibleRegionSize.cy = pb->height;
        g->Stride = pbwddm_pitch(pb->width, 4);
        g->PixelFormat = source_formats[i];
        g->ColorBasis = D3DKMDT_CB_SCRGB;
        g->PixelValueAccessMode = D3DKMDT_PVAM_DIRECT;
        status = set.api->pfnAddMode(set.handle, mode);
        if (!NT_SUCCESS(status))
            set.api->pfnReleaseModeInfo(set.handle, mode);
    }
    if (NT_SUCCESS(status))
        status = api->pfnAssignSourceModeSet(vidpn, PB_SOURCE, set.handle);
    if (!NT_SUCCESS(status))
        api->pfnReleaseSourceModeSet(vidpn, set.handle);
    return status;
}

static NTSTATUS offer_target(const struct pb_adapter *pb, D3DKMDT_HVIDPN vidpn,
                             const DXGK_VIDPN_INTERFACE *api)
{
    D3DKMDT_VIDPN_TARGET_MODE *mode;
    struct target_set set;
    NTSTATUS status = api->pfnCreateNewTargetModeSet(vidpn, PB_TARGET, &set.handle, &set.api);

    if (!NT_SUCCESS(status))
        return status;
    status = set.api->pfnCreateNewModeInfo(set.handle, &mode);
    if (NT_SUCCESS(status)) {
        signal_info(pb, &mode->VideoSignalInfo);
        mode->Preference = D3DKMDT_MP_PREFERRED;
        status = set.api->pfnAddMode(set.handle, mode);
        if (!NT_SUCCESS(status))
            set.api->pfnReleaseModeInfo(set.handle, mode);
    }
    if (NT_SUCCESS(status))
        status = api->pfnAssignTargetModeSet(vidpn, PB_TARGET, set.handle);
    if (!NT_SUCCESS(status))
        api->pfnReleaseTargetModeSet(vidpn, set.handle);
    return status;
}

/* The one path of a VidPN: TRUE in FOUND with a copy in PATH, or FALSE for an empty topology. More
 * than one path is an error, since the adapter has one source and one target. */
static NTSTATUS only_path(struct pb_adapter *pb, D3DKMDT_HVIDPN vidpn,
                          const DXGK_VIDPN_INTERFACE **api, D3DKMDT_HVIDPNTOPOLOGY *topology,
                          const DXGK_VIDPNTOPOLOGY_INTERFACE **topology_api, BOOLEAN *found,
                          D3DKMDT_VIDPN_PRESENT_PATH *path)
{
    const D3DKMDT_VIDPN_PRESENT_PATH *first;
    SIZE_T count = 0;
    NTSTATUS status;

    *found = FALSE;
    status = pb->dxgk.DxgkCbQueryVidPnInterface(vidpn, DXGK_VIDPN_INTERFACE_VERSION_V1, api);
    if (NT_SUCCESS(status))
        status = (*api)->pfnGetTopology(vidpn, topology, topology_api);
    if (NT_SUCCESS(status))
        status = (*topology_api)->pfnGetNumPaths(*topology, &count);
    if (!NT_SUCCESS(status) || !count)
        return status;
    if (count > 1)
        return STATUS_GRAPHICS_INVALID_VIDPN_TOPOLOGY;
    status = (*topology_api)->pfnAcquireFirstPathInfo(*topology, &first);
    if (!NT_SUCCESS(status))
        return status;
    *path = *first;
    *found = TRUE;
    (*topology_api)->pfnReleasePathInfo(*topology, first);
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY pb_is_supported_vidpn(const HANDLE adapter, DXGKARG_ISSUPPORTEDVIDPN *args)
{
    const DXGK_VIDPNTOPOLOGY_INTERFACE *topology_api;
    const DXGK_VIDPN_INTERFACE *api;
    D3DKMDT_HVIDPNTOPOLOGY topology;
    D3DKMDT_VIDPN_PRESENT_PATH path;
    BOOLEAN found, pinned, source_ok = FALSE, target_ok = FALSE;
    NTSTATUS status;

    args->IsVidPnSupported = FALSE;
    if (!args->hDesiredVidPn) { /* no display at all */
        args->IsVidPnSupported = TRUE;
        return STATUS_SUCCESS;
    }
    status = only_path(adapter, args->hDesiredVidPn, &api, &topology, &topology_api, &found, &path);
    if (status == STATUS_GRAPHICS_INVALID_VIDPN_TOPOLOGY)
        return STATUS_SUCCESS;
    if (!NT_SUCCESS(status))
        return status;
    if (!found) {
        args->IsVidPnSupported = TRUE;
        return STATUS_SUCCESS;
    }
    status = pinned_source(adapter, args->hDesiredVidPn, api, &pinned, &source_ok);
    if (NT_SUCCESS(status))
        status = pinned_target(adapter, args->hDesiredVidPn, api, &pinned, &target_ok);
    args->IsVidPnSupported = NT_SUCCESS(status) && path_ok(&path) && source_ok && target_ok;
    return status;
}

NTSTATUS APIENTRY pb_recommend_functional_vidpn(const HANDLE adapter,
                                                const DXGKARG_RECOMMENDFUNCTIONALVIDPN *const args)
{
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(args);
    return STATUS_GRAPHICS_NO_RECOMMENDED_FUNCTIONAL_VIDPN;
}

NTSTATUS APIENTRY pb_recommend_topology(const HANDLE adapter,
                                        const DXGKARG_RECOMMENDVIDPNTOPOLOGY *const args)
{
    UNREFERENCED_PARAMETER(adapter);
    UNREFERENCED_PARAMETER(args);
    return STATUS_GRAPHICS_NO_RECOMMENDED_VIDPN_TOPOLOGY;
}

/* Fills each mode set that is neither pinned nor the pivot with the panel's mode. */
NTSTATUS APIENTRY pb_enum_cofunc_modality(const HANDLE adapter,
                                          const DXGKARG_ENUMVIDPNCOFUNCMODALITY *const args)
{
    const DXGK_VIDPNTOPOLOGY_INTERFACE *topology_api;
    const DXGK_VIDPN_INTERFACE *api;
    D3DKMDT_HVIDPN vidpn = args->hConstrainingVidPn;
    D3DKMDT_HVIDPNTOPOLOGY topology;
    D3DKMDT_VIDPN_PRESENT_PATH path;
    BOOLEAN found, pinned, ok;
    NTSTATUS status;

    status = only_path(adapter, vidpn, &api, &topology, &topology_api, &found, &path);
    if (!NT_SUCCESS(status) || !found)
        return status;
    if (args->EnumPivotType != D3DKMDT_EPT_VIDPNSOURCE) {
        status = pinned_source(adapter, vidpn, api, &pinned, &ok);
        if (NT_SUCCESS(status) && !pinned)
            status = offer_source(adapter, vidpn, api);
    }
    if (NT_SUCCESS(status) && args->EnumPivotType != D3DKMDT_EPT_VIDPNTARGET) {
        status = pinned_target(adapter, vidpn, api, &pinned, &ok);
        if (NT_SUCCESS(status) && !pinned)
            status = offer_target(adapter, vidpn, api);
    }
    if (!NT_SUCCESS(status))
        return status;
    if (args->EnumPivotType != D3DKMDT_EPT_SCALING &&
        path.ContentTransformation.Scaling == D3DKMDT_VPPS_UNPINNED) {
        RtlZeroMemory(&path.ContentTransformation.ScalingSupport,
                      sizeof(path.ContentTransformation.ScalingSupport));
        path.ContentTransformation.ScalingSupport.Identity = 1;
    }
    if (args->EnumPivotType != D3DKMDT_EPT_ROTATION &&
        path.ContentTransformation.Rotation == D3DKMDT_VPPR_UNPINNED) {
        RtlZeroMemory(&path.ContentTransformation.RotationSupport,
                      sizeof(path.ContentTransformation.RotationSupport));
        path.ContentTransformation.RotationSupport.Identity = 1;
    }
    return topology_api->pfnUpdatePathSupportInfo(topology, &path);
}

/* The panel already runs the only mode: a commit checks it, and an empty one turns the plane off.
 * The plane comes on with the source's address and visibility. */
NTSTATUS APIENTRY pb_commit_vidpn(const HANDLE adapter, const DXGKARG_COMMITVIDPN *const args)
{
    const DXGK_VIDPNTOPOLOGY_INTERFACE *topology_api;
    const DXGK_VIDPN_INTERFACE *api;
    D3DKMDT_HVIDPNTOPOLOGY topology;
    D3DKMDT_VIDPN_PRESENT_PATH path;
    BOOLEAN found, pinned, ok;
    NTSTATUS status;

    status =
        only_path(adapter, args->hFunctionalVidPn, &api, &topology, &topology_api, &found, &path);
    if (!NT_SUCCESS(status))
        return status;
    if (!found) {
        pb_display_visible(adapter, FALSE);
        return STATUS_SUCCESS;
    }
    status = pinned_source(adapter, args->hFunctionalVidPn, api, &pinned, &ok);
    if (!NT_SUCCESS(status))
        return status;
    if (!pinned)
        pb_display_visible(adapter, FALSE);
    if (!path_ok(&path) || !ok)
        return STATUS_GRAPHICS_INVALID_VIDPN_TOPOLOGY;
    return STATUS_SUCCESS;
}

NTSTATUS APIENTRY pb_update_path(const HANDLE adapter,
                                 const DXGKARG_UPDATEACTIVEVIDPNPRESENTPATH *const args)
{
    UNREFERENCED_PARAMETER(adapter);
    return path_ok(&args->VidPnPresentPathInfo) ? STATUS_SUCCESS : STATUS_NOT_SUPPORTED;
}

/* The panel gives no descriptor, so Windows knows generic monitor modes only: adds its own. */
NTSTATUS APIENTRY pb_recommend_monitor_modes(const HANDLE adapter,
                                             const DXGKARG_RECOMMENDMONITORMODES *const args)
{
    const DXGK_MONITORSOURCEMODESET_INTERFACE *api = args->pMonitorSourceModeSetInterface;
    D3DKMDT_MONITOR_SOURCE_MODE *mode;
    NTSTATUS status = api->pfnCreateNewModeInfo(args->hMonitorSourceModeSet, &mode);

    if (!NT_SUCCESS(status))
        return status;
    signal_info(adapter, &mode->VideoSignalInfo);
    mode->ColorBasis = D3DKMDT_CB_SRGB;
    mode->ColorCoeffDynamicRanges.FirstChannel = 8;
    mode->ColorCoeffDynamicRanges.SecondChannel = 8;
    mode->ColorCoeffDynamicRanges.ThirdChannel = 8;
    mode->ColorCoeffDynamicRanges.FourthChannel = 0;
    mode->Origin = D3DKMDT_MCO_DRIVER;
    mode->Preference = D3DKMDT_MP_PREFERRED;
    status = api->pfnAddMode(args->hMonitorSourceModeSet, mode);
    if (NT_SUCCESS(status))
        return STATUS_SUCCESS;
    api->pfnReleaseModeInfo(args->hMonitorSourceModeSet, mode);
    return status == STATUS_GRAPHICS_MODE_ALREADY_IN_MODESET ? STATUS_SUCCESS : status;
}

NTSTATUS APIENTRY pb_query_vidpn_hw(const HANDLE adapter, DXGKARG_QUERYVIDPNHWCAPABILITY *args)
{
    UNREFERENCED_PARAMETER(adapter);
    RtlZeroMemory(&args->VidPnHWCaps, sizeof(args->VidPnHWCaps)); /* nothing in hardware */
    return STATUS_SUCCESS;
}
