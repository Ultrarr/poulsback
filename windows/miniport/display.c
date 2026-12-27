/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* The display of Poulsbo: the GTT, the LVDS panel's pipe B with its plane and cursor, and the
 * vblank interrupt. The panel keeps the timing and the clock the firmware lit it with; only the
 * scaler, the source size and the planes change. docs/hardware/display.md has the facts. */
#include "miniport.h"

#define ENABLE 0x80000000u

enum {
    PGETBL_CTL = 0x2020,
    G_DEBUG = 0x20fc,
    HWSTAM = 0x2098,
    VDC_IER = 0x20a0,
    VDC_IIR = 0x20a4,
    VDC_IMR = 0x20a8,
    DPLL_B = 0x6018,
    FPB0 = 0x6048,
    FPB1 = 0x604c,
    PIPEBSRC = 0x6101c,
    HTOTAL_B = 0x61000,
    VTOTAL_B = 0x6100c,
    LVDS = 0x61180,
    PP_STATUS = 0x61200,
    PP_CONTROL = 0x61204,
    PFIT_CONTROL = 0x61230,
    BLC_PWM_CTL = 0x61254,
    DSPACNTR = 0x70180,
    DSPABASE = 0x70184,
    DSPARB = 0x70030,
    CURBCNTR = 0x700c0,
    CURBBASE = 0x700c4,
    CURBPOS = 0x700c8,
    PIPEBDSL = 0x71000,
    PIPEBCONF = 0x71008,
    PIPEBSTAT = 0x71024,
    DSPBCNTR = 0x71180,
    DSPBBASE = 0x71184,
    DSPBSTRIDE = 0x71188,
    DSPBPOS = 0x7118c,
    DSPBSIZE = 0x71190,
    VGACNTRL = 0x71400,
};
#define LVDS_PIPE_B (1u << 30)
#define PIPECONF_ACTIVE (1u << 30)
#define PIPESTAT_VBLANK_ENABLE (1u << 17)
#define PIPESTAT_VBLANK (1u << 1)
#define PLANE_PIPE_B (1u << 24)
#define PLANE_BGRX8888 (6u << 26)
#define CURSOR_ARGB64 0x27u
#define CURSOR_PIPE_B (1u << 28)
#define PTE_FLAGS 9u /* valid, snooped */
#define CURSOR_BYTES (64u * 64u * 4u)

/* In the order a dark pipe takes them back. */
enum {
    SAVED_FIRST_TIMING = 3,
    SAVED_PIPE_FIRST = 12,
    SAVED_LVDS = SAVED_PIPE_FIRST,
    SAVED_PFIT,
    SAVED_PIPESRC,
    SAVED_PIPECONF,
    SAVED_PLANE_A,
    SAVED_PLANE_A_BASE,
    SAVED_PLANE,
    SAVED_BASE,
    SAVED_STRIDE,
    SAVED_POS,
    SAVED_SIZE,
    SAVED_VGA,
    SAVED_PP,
};
static const ULONG saved_registers[] = {
    FPB0,
    FPB1,
    DPLL_B,
    /* The panel's timing: total, blank and sync of each axis. */
    HTOTAL_B,
    HTOTAL_B + 4,
    HTOTAL_B + 8,
    VTOTAL_B,
    VTOTAL_B + 4,
    VTOTAL_B + 8,
    /* The panel's power-on, power-off and cycle delays. */
    PP_CONTROL + 4,
    PP_CONTROL + 8,
    PP_CONTROL + 12,
    LVDS,
    PFIT_CONTROL,
    PIPEBSRC,
    PIPEBCONF,
    DSPACNTR,
    DSPABASE,
    DSPBCNTR,
    DSPBBASE,
    DSPBSTRIDE,
    DSPBPOS,
    DSPBSIZE,
    VGACNTRL,
    PP_CONTROL,
    BLC_PWM_CTL,
    DSPARB,
    G_DEBUG,
};
C_ASSERT(ARRAYSIZE(saved_registers) <= PB_SAVED);

static ULONG rd(struct pb_adapter *pb, ULONG reg)
{
    return READ_REGISTER_ULONG((volatile ULONG *)(pb->mmio + reg));
}

static void wr(struct pb_adapter *pb, ULONG reg, ULONG value)
{
    WRITE_REGISTER_ULONG((volatile ULONG *)(pb->mmio + reg), value);
}

/* Busy waits: DxgkDdiResetDevice runs at any IRQL. */
static void stall_ms(ULONG ms)
{
    while (ms--)
        for (int i = 0; i < 20; i++)
            KeStallExecutionProcessor(50);
}

static BOOLEAN wait_register(struct pb_adapter *pb, ULONG reg, ULONG mask, ULONG want, ULONG ms)
{
    while ((rd(pb, reg) & mask) != want) {
        if (!ms--)
            return FALSE;
        stall_ms(1);
    }
    return TRUE;
}

void pb_gtt_store(struct pb_adapter *pb, ULONG first, ULONG count, const ULONG *pfn)
{
    for (ULONG i = 0; i < count; i++) {
        pb->pfn[first + i] = pfn ? pfn[i] : pb->scratch_pfn;
        WRITE_REGISTER_ULONG(&pb->gtt[first + i], pb->pfn[first + i] << PAGE_SHIFT | PTE_FLAGS);
    }
    (void)READ_REGISTER_ULONG(&pb->gtt[first]); /* posts the stores */
}

static void plane_store(struct pb_adapter *pb, ULONG control)
{
    wr(pb, DSPBCNTR, control);
    wr(pb, DSPBBASE, pb->base); /* arms the change for the next vblank */
    (void)rd(pb, DSPBBASE);
}

static void plane_update(struct pb_adapter *pb)
{
    BOOLEAN on = pb->visible && pb->stride;

    wr(pb, DSPBSTRIDE, pb->stride);
    plane_store(pb, PLANE_BGRX8888 | PLANE_PIPE_B | (on ? ENABLE : 0));
}

static void cursor_store(struct pb_adapter *pb, BOOLEAN on)
{
    wr(pb, CURBCNTR, on ? CURSOR_ARGB64 | CURSOR_PIPE_B : 0);
    wr(pb, CURBPOS, pb->cursor_position);
    wr(pb, CURBBASE, pb->stolen_pa + pb->cursor_offset); /* a physical address; arms */
}

static void pipe_off(struct pb_adapter *pb)
{
    wr(pb, PIPEBCONF, rd(pb, PIPEBCONF) & ~ENABLE);
    if (!wait_register(pb, PIPEBCONF, PIPECONF_ACTIVE, 0, 100))
        pb_log("pipe B did not report its stop\n");
    stall_ms(20); /* its last frame */
}

static void pipe_on(struct pb_adapter *pb)
{
    wr(pb, PIPEBCONF, pb->saved[SAVED_PIPECONF] | ENABLE);
    if (!wait_register(pb, PIPEBCONF, PIPECONF_ACTIVE, PIPECONF_ACTIVE, 100))
        pb_log("pipe B did not report its start\n");
    stall_ms(20);
}

/* The register has one owner at a time: the interrupt, its DPC and Windows' calls all come here. */
void pb_display_irq(struct pb_adapter *pb, ULONG sources, BOOLEAN enable)
{
    KIRQL irql;

    KeRaiseIrql(HIGH_LEVEL, &irql);
    KeAcquireSpinLockAtDpcLevel(&pb->irq_lock);
    pb->irq = enable ? pb->irq | sources : pb->irq & ~sources;
    wr(pb, VDC_IER, pb->irq);
    (void)rd(pb, VDC_IER);
    KeReleaseSpinLockFromDpcLevel(&pb->irq_lock);
    KeLowerIrql(irql);
}

/* From a pipe that runs the panel's timing, whatever it shows, to our unscaled mode. */
static void take_pipe(struct pb_adapter *pb)
{
    wr(pb, VDC_IER, 0);
    wr(pb, VGACNTRL, ENABLE); /* the bit turns the VGA plane off */
    if (pb->saved[SAVED_PLANE_A] & ENABLE) {
        wr(pb, DSPACNTR, pb->saved[SAVED_PLANE_A] & ~ENABLE);
        wr(pb, DSPABASE, pb->saved[SAVED_PLANE_A_BASE]);
    }
    cursor_store(pb, FALSE);
    plane_store(pb, PLANE_BGRX8888 | PLANE_PIPE_B);
    stall_ms(20);
    pipe_off(pb);
    wr(pb, PFIT_CONTROL, 0);
    wr(pb, PIPEBSRC, (pb->width - 1) << 16 | (pb->height - 1));
    wr(pb, DSPBPOS, 0);
    wr(pb, DSPBSIZE, (pb->height - 1) << 16 | (pb->width - 1));
    wr(pb, DSPARB, 0x1d9c); /* the FIFO split and priority of the overlay's docs, as Linux */
    wr(pb, G_DEBUG, rd(pb, G_DEBUG) | 1u << 11);
    pipe_on(pb);
    wr(pb, HWSTAM, ~0u);
    wr(pb, PIPEBSTAT, PIPESTAT_VBLANK_ENABLE | 0xffff);
    wr(pb, VDC_IIR, ~0u);
    wr(pb, VDC_IMR, ~(PB_IRQ_VBLANK | PB_IRQ_SGX));
    pb->base_before = pb->base;
    pb->base_late = FALSE;
    pb->lit = TRUE;
    plane_update(pb);
    pb_display_irq(pb, 0, TRUE); /* what was on before a sleep */
}

/* Stolen pages at their own place, then the segment's pages, or the scratch page. */
static void gtt_init(struct pb_adapter *pb)
{
    ULONG stolen = pb->stolen_bytes >> PAGE_SHIFT;

    for (ULONG i = 0; i < stolen; i++) {
        ULONG pfn = (pb->stolen_pa >> PAGE_SHIFT) + i;
        pb_gtt_store(pb, i, 1, &pfn);
    }
    for (ULONG i = stolen; i < pb->aperture_bytes >> PAGE_SHIFT; i++)
        pb_gtt_store(pb, i, 1, pb->pfn[i] ? &pb->pfn[i] : NULL);
}

NTSTATUS pb_display_start(struct pb_adapter *pb)
{
    ULONG table = rd(pb, PGETBL_CTL), lvds = rd(pb, LVDS), bsm = 0, got = 0;
    PHYSICAL_ADDRESS pa = pb->aperture_pa;
    NTSTATUS status;

    status = pb->dxgk.DxgkCbReadDeviceSpace(pb->dxgk.DeviceHandle, DXGK_WHICHSPACE_CONFIG, &bsm,
                                            0x5c, sizeof(bsm), &got);
    if (!NT_SUCCESS(status) || got != sizeof(bsm))
        return NT_SUCCESS(status) ? STATUS_DEVICE_CONFIGURATION_ERROR : status;
    bsm &= ~0xfffffu;
    table &= ~0xfffu;
    /* The table's own pages and the page below it are no memory to use. */
    if (table <= bsm + PAGE_SIZE + CURSOR_BYTES || table - bsm > 64u << 20) {
        pb_log("stolen memory 0x%08lx with a table at 0x%08lx\n", bsm, table);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    pb->stolen_pa = bsm;
    pb->stolen_bytes = table - bsm - PAGE_SIZE;
    pb->cursor_offset = (pb->stolen_bytes - CURSOR_BYTES) & ~(CURSOR_BYTES - 1);
    pb->segment_base = (pb->stolen_bytes + 0xfffffu) & ~0xfffffu;
    pb->segment_bytes = pb->aperture_bytes - pb->segment_base;

    for (ULONG i = 0; i < ARRAYSIZE(saved_registers); i++)
        pb->saved[i] = rd(pb, saved_registers[i]);
    if (!(pb->saved[SAVED_PIPECONF] & ENABLE) ||
        (lvds & (ENABLE | LVDS_PIPE_B)) != (ENABLE | LVDS_PIPE_B)) {
        pb_log("the firmware left no panel on pipe B: PIPEBCONF 0x%08lx, LVDS 0x%08lx\n",
               pb->saved[SAVED_PIPECONF], lvds);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    pb->width = (rd(pb, HTOTAL_B) & 0xfff) + 1;
    pb->htotal = (rd(pb, HTOTAL_B) >> 16 & 0x1fff) + 1;
    pb->height = (rd(pb, VTOTAL_B) & 0xfff) + 1;
    pb->vtotal = (rd(pb, VTOTAL_B) >> 16 & 0x1fff) + 1;
    if (pb->width < 640 || pb->width > 2048 || pb->height < 480 || pb->height > 2048 ||
        pb->htotal <= pb->width || pb->vtotal <= pb->height) {
        pb_log("panel timing %lux%lu of %lux%lu\n", pb->width, pb->height, pb->htotal, pb->vtotal);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    pa.QuadPart += pb->cursor_offset;
    status = pb->dxgk.DxgkCbMapMemory(pb->dxgk.DeviceHandle, pa, CURSOR_BYTES, FALSE, FALSE,
                                      MmNonCached, &pb->cursor);
    if (!NT_SUCCESS(status))
        return status;
    gtt_init(pb);
    take_pipe(pb);
    pb_log("panel %lux%lu, stolen %lu KiB at 0x%08lx, segment %lu MiB\n", pb->width, pb->height,
           pb->stolen_bytes >> 10, bsm, pb->segment_bytes >> 20);
    return STATUS_SUCCESS;
}

/* Also the way to a blue screen, at any IRQL. */
void pb_display_stop(struct pb_adapter *pb)
{
    if (!pb->lit)
        return;
    pb->lit = FALSE;
    wr(pb, VDC_IER, 0);
    wr(pb, VDC_IMR, ~0u);
    cursor_store(pb, FALSE);
    plane_store(pb, PLANE_BGRX8888 | PLANE_PIPE_B);
    stall_ms(20);
    pipe_off(pb);
    for (ULONG i = SAVED_PFIT; i <= SAVED_PIPESRC; i++)
        wr(pb, saved_registers[i], pb->saved[i]);
    pipe_on(pb);
    /* Each base after its control, as the base arms them. */
    for (ULONG i = SAVED_STRIDE; i <= SAVED_VGA; i++)
        wr(pb, saved_registers[i], pb->saved[i]);
    wr(pb, DSPBCNTR, pb->saved[SAVED_PLANE]);
    wr(pb, DSPBBASE, pb->saved[SAVED_BASE]);
    if (pb->saved[SAVED_PLANE_A] & ENABLE) {
        wr(pb, DSPACNTR, pb->saved[SAVED_PLANE_A]);
        wr(pb, DSPABASE, pb->saved[SAVED_PLANE_A_BASE]);
    }
}

void pb_display_sleep(struct pb_adapter *pb)
{
    if (!pb->lit)
        return;
    pb->lit = FALSE;
    wr(pb, VDC_IER, 0);
    cursor_store(pb, FALSE);
    plane_store(pb, PLANE_BGRX8888 | PLANE_PIPE_B);
    stall_ms(20);
    pipe_off(pb);
}

/* The firmware may have lit the panel again or not; a dark one gets the state it had at the start:
 * clock, timing, port, then pipe and panel power. */
NTSTATUS pb_display_wake(struct pb_adapter *pb)
{
    if (pb->lit)
        return STATUS_SUCCESS;
    gtt_init(pb);
    if (!(rd(pb, DPLL_B) & ENABLE)) {
        wr(pb, FPB0, pb->saved[0]);
        wr(pb, FPB1, pb->saved[1]);
        wr(pb, DPLL_B, pb->saved[2]);
        (void)rd(pb, DPLL_B);
        stall_ms(1);
        wr(pb, LVDS, pb->saved[SAVED_LVDS]);
        wr(pb, DPLL_B, pb->saved[2]);
        (void)rd(pb, DPLL_B);
        stall_ms(1);
    }
    for (ULONG i = SAVED_FIRST_TIMING; i < SAVED_PIPE_FIRST; i++)
        wr(pb, saved_registers[i], pb->saved[i]);
    take_pipe(pb);
    wr(pb, BLC_PWM_CTL, pb->saved[SAVED_PP + 1]);
    wr(pb, PP_CONTROL, pb->saved[SAVED_PP]);
    if ((pb->saved[SAVED_PP] & 1) && !wait_register(pb, PP_STATUS, ENABLE, ENABLE, 1000)) {
        pb_log("the panel did not power up\n");
        return STATUS_IO_TIMEOUT;
    }
    return STATUS_SUCCESS;
}

void pb_display_base(struct pb_adapter *pb, ULONG address, ULONG stride)
{
    pb->base_before = pb->base;
    pb->base = address;
    if (!pb->lit) {
        pb->stride = stride;
        return;
    }
    if (stride != pb->stride) {
        pb->stride = stride;
        plane_update(pb);
    } else {
        wr(pb, DSPBBASE, address);
        (void)rd(pb, DSPBBASE);
    }
    /* A vblank whose interrupt has not run yet may have been too early for this store. */
    pb->base_late = !!(rd(pb, VDC_IIR) & PB_IRQ_VBLANK);
}

void pb_display_visible(struct pb_adapter *pb, BOOLEAN visible)
{
    pb->visible = visible;
    if (pb->lit)
        plane_update(pb);
}

BOOLEAN pb_display_irq_take(struct pb_adapter *pb, ULONG source)
{
    if (!(pb->irq & source) || !(rd(pb, VDC_IIR) & source))
        return FALSE;
    wr(pb, VDC_IIR, source);
    return TRUE;
}

void pb_display_vsync(struct pb_adapter *pb, BOOLEAN enable)
{
    if (pb->lit) {
        if (enable) {
            wr(pb, PIPEBSTAT, PIPESTAT_VBLANK_ENABLE | 0xffff);
            wr(pb, VDC_IIR, PB_IRQ_VBLANK);
            pb->base_late = FALSE;
        }
        pb_display_irq(pb, PB_IRQ_VBLANK, enable);
    }
}

BOOLEAN pb_display_interrupt(struct pb_adapter *pb)
{
    DXGKARGCB_NOTIFY_INTERRUPT_DATA vsync = {.InterruptType = DXGK_INTERRUPT_CRTC_VSYNC};
    ULONG status;

    /* The identity bit first: a vblank between the two clears raises it again. */
    if (!pb->lit || !pb_display_irq_take(pb, PB_IRQ_VBLANK))
        return FALSE;
    status = rd(pb, PIPEBSTAT);
    wr(pb, PIPEBSTAT, PIPESTAT_VBLANK_ENABLE | (status & 0xffff));
    (void)rd(pb, PIPEBSTAT);
    if (!(status & PIPESTAT_VBLANK))
        return TRUE;
    vsync.CrtcVsync.VidPnTargetId = PB_TARGET;
    vsync.CrtcVsync.PhysicalAddress.LowPart = pb->base_late ? pb->base_before : pb->base;
    pb->base_late = FALSE;
    pb->dxgk.DxgkCbNotifyInterrupt(pb->dxgk.DeviceHandle, &vsync);
    pb->dxgk.DxgkCbQueueDpc(pb->dxgk.DeviceHandle);
    return TRUE;
}

void pb_display_scanline(struct pb_adapter *pb, ULONG *line, BOOLEAN *blank)
{
    ULONG at = pb->lit ? rd(pb, PIPEBDSL) & 0x1fff : pb->height;

    *blank = at >= pb->height;
    *line = *blank ? pb->height - 1 : at;
}

/* A monochrome shape has two bit masks, AND over XOR. A pixel that inverts the screen has no ARGB
 * colour: such a shape is refused and Windows draws the pointer itself. */
static BOOLEAN mono_pixel(const DXGKARG_SETPOINTERSHAPE *shape, ULONG x, ULONG y, ULONG *argb)
{
    const UCHAR *row = (const UCHAR *)shape->pPixels + y * shape->Pitch;
    ULONG bit = 0x80u >> (x & 7);
    BOOLEAN keep = !!(row[x >> 3] & bit);
    BOOLEAN flip = !!(row[shape->Height * shape->Pitch + (x >> 3)] & bit);

    *argb = keep ? 0 : flip ? 0xffffffffu : 0xff000000u;
    return !(keep && flip);
}

NTSTATUS pb_cursor_shape(struct pb_adapter *pb, const DXGKARG_SETPOINTERSHAPE *shape)
{
    BOOLEAN mono = shape->Flags.Monochrome;
    volatile ULONG *image = pb->cursor;

    pb->cursor_valid = FALSE;
    if (pb->lit)
        cursor_store(pb, FALSE);
    if ((!mono && !shape->Flags.Color) || shape->Width > 64 || shape->Height > 64)
        return STATUS_NOT_SUPPORTED;
    for (ULONG y = 0; mono && y < shape->Height; y++)
        for (ULONG x = 0; x < shape->Width; x++) {
            ULONG argb;
            if (!mono_pixel(shape, x, y, &argb))
                return STATUS_NOT_SUPPORTED;
        }
    for (ULONG y = 0; y < 64; y++)
        for (ULONG x = 0; x < 64; x++) {
            const UCHAR *row = (const UCHAR *)shape->pPixels + y * shape->Pitch;
            ULONG argb = 0;

            if (x < shape->Width && y < shape->Height) {
                if (mono)
                    (void)mono_pixel(shape, x, y, &argb);
                else
                    argb = ((const ULONG *)row)[x];
            }
            WRITE_REGISTER_ULONG(&image[y * 64 + x], argb);
        }
    pb->cursor_valid = TRUE;
    return STATUS_SUCCESS;
}

static ULONG sign_magnitude(INT v)
{
    return v < 0 ? 0x8000u | (ULONG)-v : (ULONG)v;
}

void pb_cursor_position(struct pb_adapter *pb, const DXGKARG_SETPOINTERPOSITION *position)
{
    INT x = position->X, y = position->Y;
    BOOLEAN on = position->Flags.Visible && pb->cursor_valid && x > -64 && y > -64 &&
                 x < (INT)pb->width && y < (INT)pb->height;

    if (on)
        pb->cursor_position = sign_magnitude(y) << 16 | sign_magnitude(x);
    if (pb->lit)
        cursor_store(pb, on);
}
