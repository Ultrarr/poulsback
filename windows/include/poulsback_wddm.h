/* SPDX-License-Identifier: MIT OR GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* What the Windows display miniport and its Direct3D 9 user-mode driver tell each other, all of it
 * in the private data that dxgkrnl carries between them. Plain C types: kernel and user code of the
 * same 32-bit driver include it. Every structure starts with MAGIC and VERSION; the reader refuses
 * another version. Reserved words are zero. */
#ifndef POULSBACK_WDDM_H
#define POULSBACK_WDDM_H

#define PBWDDM_MAGIC 0x57425350u /* "PSBW" */
#define PBWDDM_VERSION 2u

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
/* With PBWDDM_ADAPTER_SGX: the video decoder's firmware runs, so the VIDEO requests are answered.
 * Without it the user-mode driver offers no decoding. */
#define PBWDDM_ADAPTER_VIDEO 2u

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

/* ---- the SGX, with PBWDDM_ADAPTER_SGX ---- */

/* A request to DxgkDdiEscape, through pfnEscapeCb with the device's handle: this header, then the
 * operation's structure, then the arrays that it names. Its structures are those of
 * include/uapi/poulsback, and they mean what they mean there, with three differences:
 *   - a pointer (bos, ta_regs, raster_regs, surfaces, ops, data) is the array's offset in bytes
 *     from this header, 8-byte aligned and inside SIZE;
 *   - out_syncobj is a word of the status page (PBWDDM_ESCAPE_OPEN) and in_syncobj is 0;
 *   - mmap_offset is 0.
 * One WDDM device is one file there: its buffers, contexts and address space are its own, and
 * DxgkDdiDestroyDevice gives back what is left. The miniport checks a request as the Linux driver
 * checks an ioctl and answers with the same errors: a capacity error at once, the user-mode side
 * waits and asks again. Only a SUBMIT may wait, up to two seconds, for memory of earlier jobs. */
struct pbwddm_escape {
    unsigned magic, version;
    unsigned op;   /* PBWDDM_ESCAPE_* */
    unsigned size; /* bytes, this header included */
    int result;    /* out: 0 or a negative Linux errno */
    unsigned reserved[3];
};
enum {
    PBWDDM_ESCAPE_OPEN = 1,        /* struct pbwddm_open, once a device and first */
    PBWDDM_ESCAPE_BO_CREATE = 2,   /* struct poulsback_bo_create */
    PBWDDM_ESCAPE_BO_CLOSE = 3,    /* struct pbwddm_bo; jobs that name the buffer keep it */
    PBWDDM_ESCAPE_BO_MAP = 4,      /* struct pbwddm_bo: ADDRESS until BO_CLOSE */
    PBWDDM_ESCAPE_CODE_WRITE = 5,  /* struct poulsback_bo_code_write, the code */
    PBWDDM_ESCAPE_CONTEXT = 6,     /* struct poulsback_context_create */
    PBWDDM_ESCAPE_CONTEXT_END = 7, /* struct poulsback_context_destroy */
    PBWDDM_ESCAPE_SUBMIT = 8,      /* struct poulsback_submit, its arrays */
    PBWDDM_ESCAPE_SUBMIT_2D = 9,   /* struct poulsback_submit_2d, its arrays */
    PBWDDM_ESCAPE_CANCEL = 10,     /* struct pbwddm_command: a job that was never run */
    PBWDDM_ESCAPE_SURFACE = 11,    /* struct pbwddm_bo: a buffer over ALLOCATION */
    PBWDDM_ESCAPE_VIDEO_INFO = 12, /* struct poulsback_video_info */
    /* struct poulsback_video_submit, its bos: one picture, which starts at once and not by a RUN,
     * as no other process waits for the decoder. A buffer over an allocation is refused: the
     * decoder may still write after a failed picture. The user-mode side reads the picture's word
     * of the status page before it sends a job that reads the picture, so that no RUN waits for
     * the decoder while the desktop waits for that RUN. */
    PBWDDM_ESCAPE_VIDEO_SUBMIT = 13
};
struct pbwddm_open {
    unsigned event;    /* a user-mode event handle, set after each change of the status page */
    unsigned status;   /* out: the user-mode address of the status page, read-only there */
    unsigned words;    /* out: its 32-bit words */
    unsigned features; /* out: POULSBACK_BO_FEATURE_* */
    unsigned reserved[4];
};
/* A word of the status page belongs to one job from the user-mode side's choice of it until that
 * side has read the outcome. The user-mode side cannot write there: SUBMIT sets the word to 0, and
 * the end of the job sets it to 1, or to a negative Linux errno. Word 0 is never used. */

struct pbwddm_bo {
    unsigned handle;     /* out of SURFACE */
    unsigned allocation; /* D3DKMT_HANDLE, for SURFACE */
    unsigned address;    /* out of BO_MAP: user mode, cached or write-combined as created */
    unsigned bo_class;   /* out of SURFACE: POULSBACK_BO_CLASS_* */
    unsigned long long size, gpu_va; /* out of SURFACE */
};
/* A buffer over an allocation keeps its SGX address while the allocation lives. Its pages are there
 * only while a job that names the allocation runs, so every command that runs such a job lists the
 * allocation. The CPU reaches it through pfnLockCb, BO_MAP refuses it. */

/* The start of a command buffer for pfnRenderCb. The miniport copies and checks it in
 * DxgkDdiRender; a buffer it does not know fails there. Copies to the screen are none of these:
 * pfnPresentCb names the two allocations and DxgkDdiPresent makes the copy or the flip. */
struct pbwddm_command {
    unsigned magic, version;
    unsigned op;   /* PBWDDM_COMMAND_* */
    unsigned size; /* bytes, this header included */
    unsigned job;  /* of RUN; 0 for NONE */
    unsigned reserved[3];
};
enum {
    PBWDDM_COMMAND_NONE = 0, /* no work: only a fence completes */
    /* Runs JOB, which a SUBMIT or SUBMIT_2D of the same device checked and kept. A job starts only
     * by this command, so that dxgkrnl's scheduler orders it with the other processes' work. The
     * allocation list names what the job uses: a context's has 128 entries or more. */
    PBWDDM_COMMAND_RUN = 1
};

/* SUBMIT and SUBMIT_2D: the Linux structure, padded to this union, then the command that runs the
 * job, which the miniport fills. */
#define PBWDDM_SUBMIT_BYTES 88u

#endif
