/* SPDX-License-Identifier: MIT OR GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* What the Windows display miniport and its Direct3D 9 user-mode driver tell each other, all of it
 * in the private data that dxgkrnl carries between them. Plain C types: kernel and user code of the
 * same 32-bit driver include it. Every structure starts with MAGIC and VERSION; the reader refuses
 * another version. Reserved words are zero. */
#ifndef POULSBACK_WDDM_H
#define POULSBACK_WDDM_H

#define PBWDDM_MAGIC 0x57425350u /* "PSBW" */
#define PBWDDM_VERSION 1u

/* DXGKQAITYPE_UMDRIVERPRIVATE: the miniport fills it, the user-mode driver reads it through
 * pfnQueryAdapterInfoCb when d3d9.dll opens the adapter. */
struct pbwddm_adapter {
    unsigned magic, version;
    unsigned flags; /* PBWDDM_ADAPTER_* */
    unsigned pci_device, core_revision;
    unsigned reserved[11];
};
/* The SGX engine takes commands. Without it the user-mode driver renders on the CPU into locked
 * allocations and sends PBWDDM_COMMAND_NONE only. */
#define PBWDDM_ADAPTER_SGX 1u

/* The private data of one allocation (DXGK_ALLOCATIONINFO.pPrivateDriverData, and after an open
 * D3DDDI_OPENALLOCATIONINFO's). The user-mode driver fills it for pfnAllocateCb. For the standard
 * allocations dxgkrnl asks for by itself DxgkDdiGetStandardAllocationDriverData fills it, so the
 * user-mode driver can open those alike: the desktop's shared primary and GDI's window surfaces.
 * Each surface of a flip chain is an allocation of the one resource, with a structure of its own;
 * other resources have one. The resource itself has no private data. */
struct pbwddm_allocation {
    unsigned magic, version;
    unsigned kind;   /* PBWDDM_ALLOCATION_* */
    unsigned format; /* D3DDDIFORMAT */
    unsigned width, height;
    unsigned pitch; /* bytes; pbwddm_pitch() of the width */
    unsigned size;  /* bytes; pitch times height, in whole pages */
    unsigned flags; /* PBWDDM_ALLOCATION_*_FLAG */
    /* of a primary */
    unsigned source, refresh_numerator, refresh_denominator;
    unsigned reserved[4];
};
enum {
    PBWDDM_ALLOCATION_PRIMARY = 1, /* the display plane may show it */
    PBWDDM_ALLOCATION_SURFACE = 2, /* a texture or render target another process may open */
    PBWDDM_ALLOCATION_SHADOW = 3,  /* D3DKMDT_STANDARDALLOCATION_SHADOWSURFACE */
    PBWDDM_ALLOCATION_STAGING = 4, /* D3DKMDT_STANDARDALLOCATION_STAGINGSURFACE */
    PBWDDM_ALLOCATION_GDI = 5      /* D3DKMDT_STANDARDALLOCATION_GDISURFACE */
};
/* pfnLockCb gives a linear view of PITCH bytes a row, the top row first. All kinds have it. */
#define PBWDDM_ALLOCATION_CPU_FLAG 1u
/* The CPU's cache holds the pages, for surfaces that the CPU reads. Never a primary: the display
 * does not look into the cache. */
#define PBWDDM_ALLOCATION_CACHED_FLAG 2u

/* Rows are linear and start on 128 bytes: the 2D core's rule, above the display plane's 64. */
#define PBWDDM_PITCH_ALIGN 128u
static __inline unsigned pbwddm_pitch(unsigned width, unsigned bytes_per_pixel)
{
    return (width * bytes_per_pixel + PBWDDM_PITCH_ALIGN - 1u) & ~(PBWDDM_PITCH_ALIGN - 1u);
}
static __inline unsigned pbwddm_size(unsigned pitch, unsigned height)
{
    return (pitch * height + 4095u) & ~4095u;
}

/* The start of a command buffer for pfnRenderCb. The miniport copies and checks it in
 * DxgkDdiRender; a buffer it does not know fails there. Copies to the screen are none of these:
 * pfnPresentCb names the two allocations and DxgkDdiPresent makes the copy or the flip. */
struct pbwddm_command {
    unsigned magic, version;
    unsigned op;   /* PBWDDM_COMMAND_* */
    unsigned size; /* bytes, this header included */
};
enum {
    PBWDDM_COMMAND_NONE = 0 /* no work: only a fence completes */
};

#endif
