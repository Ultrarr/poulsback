/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* The WDDM 1.1 display miniport of the GMA 500 for 32-bit Windows 7. */
#ifndef POULSBACK_MINIPORT_H
#define POULSBACK_MINIPORT_H

#include <ntddk.h>
#include <dispmprt.h>
#include "../include/poulsback_wddm.h"

#define PB_TAG 'kcbP'
/* Severity "error" is the one Windows prints without a debug filter. */
#define pb_log(...) DbgPrintEx(DPFLTR_IHVVIDEO_ID, DPFLTR_ERROR_LEVEL, "poulsback: " __VA_ARGS__)

/* The one source, and the one target: the LVDS panel on pipe B. */
#define PB_SOURCE 0u
#define PB_TARGET 0u
#define PB_SEGMENT 1u
#define PB_GTT_ENTRIES 65536u

/* ---- Packets: the software engine's commands, in the private data of a DMA buffer ---- */

/* One surface as the engine reaches it. ADDRESS is an aperture offset that DxgkDdiPatch fills. */
struct pb_surface {
    ULONG address, pitch;
    BOOLEAN cached;
};
enum pb_op { PB_OP_NONE, PB_OP_COPY, PB_OP_FILL, PB_OP_MAP, PB_OP_UNMAP, PB_OP_PATTERN };
struct pb_packet {
    ULONG magic, op;
    union {
        struct {
            struct pb_surface dst, src;
            RECT dst_rect, src_rect;
            ULONG color, count;
            RECT rects[1]; /* in destination pixels, inside the destination */
        } copy;            /* PB_OP_COPY and PB_OP_FILL */
        struct {
            ULONG first, count;
            ULONG pfn[1]; /* PB_OP_MAP only */
        } pages;
        struct {
            ULONG address, size, pattern;
        } pattern;
    };
};
#define PB_PACKET_MAGIC 0x54504250u
#define PB_PRIVATE_BYTES 16384u /* the private data of every DMA buffer: one packet */
#define PB_DMA_BYTES 4096u      /* DMA buffers hold no commands; dxgkrnl wants them non-empty */

struct pb_job {
    struct pb_packet *packet; /* NULL for a preemption request */
    ULONG fence;
};
#define PB_RING 256u

/* A kernel window onto aperture pages, for the engine's thread alone. */
#define PB_WINDOW_PAGES 1024u
struct pb_window {
    void *va;
    MDL *mdl;
};

struct pb_allocation {
    struct pbwddm_allocation desc;
};

/* Registers the driver saves from the firmware and writes back. */
#define PB_SAVED 32u

struct pb_adapter {
    DXGKRNL_INTERFACE dxgk;
    PHYSICAL_ADDRESS mmio_pa, aperture_pa, gtt_pa;
    ULONG aperture_bytes;
    volatile UCHAR *mmio;
    volatile ULONG *gtt;
    void *cursor;
    ULONG stolen_pa, stolen_bytes, cursor_offset;
    /* What each aperture page shows. The engine's thread owns entries of the segment. */
    ULONG *pfn;
    void *scratch;
    ULONG scratch_pfn;
    ULONG segment_base, segment_bytes;

    /* Display */
    ULONG width, height, htotal, vtotal;
    ULONG saved[PB_SAVED];
    BOOLEAN lit;     /* the pipe shows our mode, registers may be read */
    BOOLEAN visible; /* the source wants its plane on */
    ULONG stride;
    ULONG cursor_position;
    BOOLEAN cursor_valid;
    /* The plane base last stored and the one before it, which the plane still shows at the next
     * vblank interrupt when the store was late for that vblank. */
    volatile ULONG base, base_before;
    volatile BOOLEAN base_late;

    /* Engine */
    KSPIN_LOCK lock; /* ring, hung */
    struct pb_job ring[PB_RING];
    ULONG head, tail;
    BOOLEAN hung, exit;
    KEVENT wake, idle;
    void *thread;
    struct pb_window window[2];
    ULONG completed_fence;
    ULONG test_hang; /* jobs until the engine stops once; 0 is off */
};

/* ---- display.c ---- */
NTSTATUS pb_display_start(struct pb_adapter *);
void pb_display_stop(struct pb_adapter *);  /* gives the screen back to the firmware's mode */
void pb_display_sleep(struct pb_adapter *); /* D3 */
NTSTATUS pb_display_wake(struct pb_adapter *);
void pb_display_base(struct pb_adapter *, ULONG address, ULONG stride); /* up to device IRQL */
void pb_display_visible(struct pb_adapter *, BOOLEAN);
void pb_display_vsync(struct pb_adapter *, BOOLEAN enable);
BOOLEAN pb_display_interrupt(struct pb_adapter *);
void pb_display_scanline(struct pb_adapter *, ULONG *line, BOOLEAN *blank);
NTSTATUS pb_cursor_shape(struct pb_adapter *, const DXGKARG_SETPOINTERSHAPE *);
void pb_cursor_position(struct pb_adapter *, const DXGKARG_SETPOINTERPOSITION *);
void pb_gtt_store(struct pb_adapter *, ULONG first, ULONG count, const ULONG *pfn); /* NULL: none */

/* ---- engine.c ---- */
NTSTATUS pb_engine_start(struct pb_adapter *);
void pb_engine_stop(struct pb_adapter *);
NTSTATUS pb_engine_push(struct pb_adapter *, struct pb_packet *, ULONG fence);
void pb_engine_reset(struct pb_adapter *); /* drops every job, then no job touches memory */

/* ---- memory.c ---- */
DXGKDDI_CREATEALLOCATION pb_create_allocation;
DXGKDDI_DESTROYALLOCATION pb_destroy_allocation;
DXGKDDI_DESCRIBEALLOCATION pb_describe_allocation;
DXGKDDI_GETSTANDARDALLOCATIONDRIVERDATA pb_standard_allocation;
DXGKDDI_OPENALLOCATIONINFO pb_open_allocation;
DXGKDDI_CLOSEALLOCATION pb_close_allocation;
DXGKDDI_CREATEDEVICE pb_create_device;
DXGKDDI_DESTROYDEVICE pb_destroy_device;
DXGKDDI_CREATECONTEXT pb_create_context;
DXGKDDI_DESTROYCONTEXT pb_destroy_context;
DXGKDDI_RENDER pb_render;
DXGKDDI_PRESENT pb_present;
DXGKDDI_BUILDPAGINGBUFFER pb_build_paging_buffer;
DXGKDDI_PATCH pb_patch;
DXGKDDI_SUBMITCOMMAND pb_submit_command;

/* ---- vidpn.c ---- */
DXGKDDI_ISSUPPORTEDVIDPN pb_is_supported_vidpn;
DXGKDDI_RECOMMENDFUNCTIONALVIDPN pb_recommend_functional_vidpn;
DXGKDDI_ENUMVIDPNCOFUNCMODALITY pb_enum_cofunc_modality;
DXGKDDI_COMMITVIDPN pb_commit_vidpn;
DXGKDDI_UPDATEACTIVEVIDPNPRESENTPATH pb_update_path;
DXGKDDI_RECOMMENDMONITORMODES pb_recommend_monitor_modes;
DXGKDDI_RECOMMENDVIDPNTOPOLOGY pb_recommend_topology;
DXGKDDI_QUERYVIDPNHWCAPABILITY pb_query_vidpn_hw;

#endif
