/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* The WDDM 1.1 display miniport of the GMA 500 for 32-bit Windows 7. */
#ifndef POULSBACK_MINIPORT_H
#define POULSBACK_MINIPORT_H

#include <ntddk.h>
#include <dispmprt.h>
#include <stdbool.h>
#include <stdint.h>
#include "../include/poulsback_wddm.h"
#include "../sgx/sgx.h"

#define PB_TAG 'kcbP'
/* Up to DISPATCH_LEVEL it also keeps the line, and pb_log_save, at PASSIVE_LEVEL, writes them to the
 * disk as "Log" in the service's registry key: a machine without a debugger has no other trace. */
void __cdecl pb_log(const char *format, ...);
void pb_log_save(void);
/* "Sgx" in the same key, for the next start: off while a timeout is in doubt, as before once the
 * SGX has recovered, and deleted when it is lost. At PASSIVE_LEVEL. */
enum pb_sgx_permit { PB_SGX_DOUBT, PB_SGX_AGAIN, PB_SGX_NEVER };
void pb_sgx_permit(enum pb_sgx_permit);

/* The one source, and the one target: the LVDS panel on pipe B. */
#define PB_SOURCE 0u
#define PB_TARGET 0u
#define PB_SEGMENT 1u
#define PB_GTT_ENTRIES 65536u
#define PB_USES 128u /* the allocations one command may name */

/* Interrupt sources in the display controller's registers. */
#define PB_IRQ_VBLANK (1u << 5)
#define PB_IRQ_SGX (1u << 18)
#define PB_IRQ_MSVDX (1u << 19)

/* ---- Packets: the software engine's commands, in the private data of a DMA buffer ---- */

/* One surface as the engine reaches it. ADDRESS is an aperture offset that DxgkDdiPatch fills. */
struct pb_surface {
    ULONG address, pitch;
    BOOLEAN cached;
};
enum pb_op { PB_OP_NONE, PB_OP_COPY, PB_OP_FILL, PB_OP_MAP, PB_OP_UNMAP, PB_OP_PATTERN, PB_OP_RUN };
struct pb_allocation;
struct pb_packet {
    ULONG magic, op;
    ULONG bytes;            /* to the next packet of the buffer */
    struct pb_packet *next; /* of the same submission; paging buffers have several */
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
        struct {
            struct sgx_client *client;
            ULONG job, count;
            struct pb_use {
                struct pb_allocation *allocation;
                ULONG address;
            } use[1];
        } run; /* PB_OP_RUN: a job of the SGX. PB_OP_NONE of a client: JOB is sgx_jobs_mark()'s */
    };
};
#define PB_PACKET_MAGIC 0x54504250u
#define PB_PRIVATE_BYTES 16384u /* the private data of every DMA buffer: its packets */
#define PB_DMA_BYTES 4096u      /* DMA buffers hold no commands; dxgkrnl wants them non-empty */

struct pb_job {
    struct pb_adapter *pb;
    struct pb_packet *packet; /* the first; NULL for a preemption request */
    ULONG fence;
    volatile BOOLEAN done;
    BOOLEAN dropped; /* by a timeout: nothing is reported */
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
    struct sgx_surface *surface; /* NULL while the SGX is off */
    ULONG placed;                /* the aperture offset whose pages the SGX sees, or 0 */
    LIST_ENTRY link;             /* of those that are placed */
};

struct pb_device {
    struct pb_adapter *pb;
    struct sgx_client *client; /* NULL: no SGX */
};

/* What the source shows. The panel fitter makes it the panel's height, and its width by the shape of
 * the picture or, stretched, the panel's. */
struct pb_mode {
    ULONG width, height;
    BOOLEAN stretched; /* never set in the panel's own mode */
};

#define PB_SAVED 11u /* registers kept from the firmware */
#define PB_FLAGS 7u  /* the video BIOS's own notes in the chip */
#define PB_TIMING 6u /* total, blank and sync of each axis */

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
    ULONG width, height, htotal, vtotal; /* the panel */
    struct pb_mode mode;
    ULONG saved[PB_SAVED], timing[PB_TIMING], flags[PB_FLAGS];
    ULONG backlight; /* its register before the panel went dark */
    BOOLEAN lit;     /* the pipe shows our mode, registers may be read */
    BOOLEAN visible; /* the source wants its plane on */
    BOOLEAN vsync;   /* Windows wants the vblank interrupt */
    ULONG stride;    /* 0 until the mode has a surface: the plane is off */
    ULONG cursor_position;
    BOOLEAN cursor_valid;
    /* The plane base last stored and the one before it, which the plane still shows at the next
     * vblank interrupt when the store was late for that vblank. */
    volatile ULONG base, base_before;
    volatile BOOLEAN base_late;
    KSPIN_LOCK irq_lock; /* irq; taken with interrupts off */
    ULONG irq;           /* the sources that are on */

    /* Engine */
    KSPIN_LOCK lock; /* ring, hung */
    struct pb_job ring[PB_RING];
    /* Jobs enter at HEAD and start at TAIL in turn. The SGX's end later, and fences are reported in
     * order at REPORTED. */
    ULONG head, tail, reported;
    const struct pb_job *current; /* what the thread works on */
    BOOLEAN hung, exit;
    KEVENT wake, idle;
    void *thread;
    struct pb_window window[2];
    ULONG completed_fence;
    ULONG test_hang; /* jobs until the engine stops once; 0 is off */

    /* The SGX */
    BOOLEAN sgx;
    BOOLEAN sgx_lost;   /* until the machine restarts */
    BOOLEAN sgx_losing; /* just now, and not yet in the log and the registry */
    BOOLEAN sgx_told;   /* Windows has reset the driver since the loss, or does it now */
    volatile LONG sgx_event;
    BOOLEAN video; /* the decoder has started */
    volatile LONG video_event;
    FAST_MUTEX placed_lock;
    LIST_ENTRY placed;
    struct sgx_surface *used[PB_USES]; /* the engine's thread: one job's */
};

/* ---- display.c ---- */
NTSTATUS pb_display_start(struct pb_adapter *);
void pb_display_stop(struct pb_adapter *);  /* gives the screen back to the firmware's mode */
void pb_display_sleep(struct pb_adapter *); /* D3 */
NTSTATUS pb_display_wake(struct pb_adapter *);
/* The panel is dark meanwhile; after another size the plane is off until pb_display_base gives it a
 * surface. At PASSIVE_LEVEL. */
NTSTATUS pb_display_mode(struct pb_adapter *, const struct pb_mode *);
void pb_display_base(struct pb_adapter *, ULONG address, ULONG stride); /* up to device IRQL */
void pb_display_visible(struct pb_adapter *, BOOLEAN);
void pb_display_vsync(struct pb_adapter *, BOOLEAN enable);
BOOLEAN pb_display_interrupt(struct pb_adapter *);
void pb_display_irq(struct pb_adapter *, ULONG sources, BOOLEAN enable); /* any IRQL */
/* Whether SOURCE is on and has fired; its identity bit is cleared then. */
BOOLEAN pb_display_irq_take(struct pb_adapter *, ULONG source);
void pb_display_scanline(struct pb_adapter *, ULONG *line, BOOLEAN *blank);
NTSTATUS pb_cursor_shape(struct pb_adapter *, const DXGKARG_SETPOINTERSHAPE *);
/* In percent of the panel's full light. */
NTSTATUS pb_brightness_set(struct pb_adapter *, UCHAR percent);
UCHAR pb_brightness(const struct pb_adapter *);
void pb_cursor_position(struct pb_adapter *, const DXGKARG_SETPOINTERPOSITION *);
void pb_gtt_store(struct pb_adapter *, ULONG first, ULONG count, const ULONG *pfn); /* NULL: none */

/* ---- vbt.c ---- */
BOOLEAN pb_panel_size(ULONG *width, ULONG *height);

/* ---- engine.c ---- */
NTSTATUS pb_engine_start(struct pb_adapter *);
void pb_engine_stop(struct pb_adapter *);
NTSTATUS pb_engine_push(struct pb_adapter *, struct pb_packet *, ULONG fence);
/* Drops every job, then no job touches memory. False: the SGX does not end one. */
BOOLEAN pb_engine_reset(struct pb_adapter *);
void pb_engine_done(struct pb_job *); /* a job that the SGX ran has ended; up to DISPATCH */
void pb_engine_drain(
    struct pb_adapter *); /* the engine's thread: until all it started have ended */

/* ---- video.c ---- */
void pb_video_start(struct pb_adapter *); /* after the SGX's */
BOOLEAN pb_video_interrupt(struct pb_adapter *);
void pb_video_dpc(struct pb_adapter *);

/* ---- sgx.c ---- */
void pb_sgx_start(struct pb_adapter *);
void pb_sgx_stop(struct pb_adapter *);
void pb_sgx_power(struct pb_adapter *, BOOLEAN on);
/* Whether the SGX was lost until the machine restarts; it is halted then. Waits for a recovery. */
BOOLEAN pb_sgx_gone(struct pb_adapter *);
void pb_sgx_restart(struct pb_adapter *); /* Windows goes on after a timeout */
BOOLEAN pb_sgx_interrupt(struct pb_adapter *);
void pb_sgx_dpc(struct pb_adapter *);
DXGKDDI_ESCAPE pb_escape;
NTSTATUS pb_sgx_surface_create(struct pb_adapter *, struct pb_allocation *);
void pb_sgx_surface_destroy(struct pb_adapter *, struct pb_allocation *);
void pb_sgx_unplace(struct pb_adapter *, ULONG first, ULONG count);
void pb_sgx_run(struct pb_adapter *, const struct pb_packet *, struct pb_job *);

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
BOOLEAN pb_mode_listed(const struct pb_adapter *, ULONG width, ULONG height);
DXGKDDI_ISSUPPORTEDVIDPN pb_is_supported_vidpn;
DXGKDDI_RECOMMENDFUNCTIONALVIDPN pb_recommend_functional_vidpn;
DXGKDDI_ENUMVIDPNCOFUNCMODALITY pb_enum_cofunc_modality;
DXGKDDI_COMMITVIDPN pb_commit_vidpn;
DXGKDDI_UPDATEACTIVEVIDPNPRESENTPATH pb_update_path;
DXGKDDI_RECOMMENDMONITORMODES pb_recommend_monitor_modes;
DXGKDDI_RECOMMENDVIDPNTOPOLOGY pb_recommend_topology;
DXGKDDI_QUERYVIDPNHWCAPABILITY pb_query_vidpn_hw;

#endif
