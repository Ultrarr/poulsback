/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* The display of Poulsbo: the GTT, the LVDS panel's pipe B with its plane and cursor, and the
 * vblank interrupt. The panel keeps the clock, the totals and the blanking of the firmware; its own
 * size comes from the video BIOS, whose graphics modes leave a smaller picture between borders.
 * Smaller modes of ours go through the panel fitter. docs/hardware/display.md has the facts. */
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
    SOFTWARE_FLAGS = 0x71410,
};
#define LVDS_PIPE_B (1u << 30)
#define LVDS_BORDER (1u << 15)
#define PFIT_DITHER (1u << 3)
#define PFIT_SCALE 0x80000660u /* on, both axes by themselves and filtered */
#define PANEL_POWER 1u
#define DUTY_CYCLE 0xffffu
#define PIPECONF_PLANES_OFF (3u << 18)
#define PIPESTAT_VBLANK_ENABLE (1u << 17)
#define PIPESTAT_VBLANK (1u << 1)
#define PLANE_PIPE_B (1u << 24)
#define PLANE_BGRX8888 (6u << 26)
#define CURSOR_ARGB64 0x27u
#define CURSOR_PIPE_B (1u << 28)
#define VGA_PIPE_B (1u << 29)
#define VGA_PLACE (3u << 24)
#define VGA_CENTERED (1u << 24)
#define CONFIG_GMCH 0x52u
#define GMCH_ENABLE 4u
#define CONFIG_STOLEN 0x5cu
#define PTE_FLAGS 9u /* valid, snooped */
#define CURSOR_BYTES (64u * 64u * 4u)

/* What a panel that lost its power gets back. */
static const ULONG saved_registers[PB_SAVED] = {
    PGETBL_CTL,     FPB0,
    FPB1,           DPLL_B,
    LVDS,           PFIT_CONTROL,
    PIPEBCONF,      VGACNTRL,
    PP_CONTROL + 4, /* the panel's power-on, power-off, cycle delays */
    PP_CONTROL + 8, PP_CONTROL + 12,
};
enum {
    SAVED_PGETBL,
    SAVED_FP0,
    SAVED_FP1,
    SAVED_DPLL,
    SAVED_LVDS,
    SAVED_PFIT,
    SAVED_PIPECONF,
    SAVED_VGA,
    SAVED_PP_DELAYS,
};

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
    (void)rd(pb, PIPEBCONF);    /* the one register that a stopped pipe lets us read */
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

/* The duty cycle of all light, from the period in the backlight register. */
static ULONG full_duty(ULONG level)
{
    return level >> 16 & 0xfffe;
}

NTSTATUS pb_brightness_set(struct pb_adapter *pb, UCHAR percent)
{
    ULONG full = full_duty(pb->backlight);

    if (!full || percent > 100)
        return STATUS_UNSUCCESSFUL;
    pb->backlight = (pb->backlight & ~DUTY_CYCLE) | max(full * percent / 100, 1);
    if (pb->lit)
        wr(pb, BLC_PWM_CTL, pb->backlight);
    return STATUS_SUCCESS;
}

UCHAR pb_brightness(const struct pb_adapter *pb)
{
    ULONG full = max(full_duty(pb->backlight), 1);

    return (UCHAR)min(((pb->backlight & DUTY_CYCLE) * 100 + full / 2) / full, 100);
}

/* Off, the panel also lets its registers be written: with its power on they may be locked. */
static BOOLEAN panel_power(struct pb_adapter *pb, BOOLEAN on)
{
    LARGE_INTEGER ms = {.QuadPart = -10000};
    ULONG level = rd(pb, BLC_PWM_CTL);

    if (!on) {
        if (level & DUTY_CYCLE)
            pb->backlight = level;
        else if (!pb->backlight) /* the firmware left it off: all light, as gma500 */
            pb->backlight = level | full_duty(level);
        wr(pb, BLC_PWM_CTL, level & ~DUTY_CYCLE);
    }
    wr(pb, PP_CONTROL, (rd(pb, PP_CONTROL) & ~PANEL_POWER) | (on ? PANEL_POWER : 0));
    for (ULONG tries = 0; !!(rd(pb, PP_STATUS) & ENABLE) != on; tries++) {
        if (tries == 2000) {
            pb_log("the panel's power stays %s: PP_STATUS 0x%08lx\n", on ? "off" : "on",
                   rd(pb, PP_STATUS));
            return FALSE;
        }
        KeDelayExecutionThread(KernelMode, FALSE, &ms);
    }
    if (on)
        wr(pb, BLC_PWM_CTL, pb->backlight);
    return TRUE;
}

/* The panel goes dark first, then the planes of a running pipe, then the pipe. */
static BOOLEAN dark(struct pb_adapter *pb)
{
    if (!panel_power(pb, FALSE))
        return FALSE;
    if (!(rd(pb, PIPEBCONF) & ENABLE))
        return TRUE;
    cursor_store(pb, FALSE);
    plane_store(pb, PLANE_BGRX8888 | PLANE_PIPE_B);
    stall_ms(20);
    wr(pb, PIPEBCONF, rd(pb, PIPEBCONF) & ~ENABLE);
    (void)rd(pb, PIPEBCONF);
    stall_ms(20); /* its last frame */
    return TRUE;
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

/* The mode's source and the panel's timing around it, on a stopped pipe with a dark panel. Beside a
 * narrower picture the panel gets borders and the timing counts from the picture's corner, as in the
 * firmware's modes: the panel sees its own blanking and syncs. */
static void mode_store(struct pb_adapter *pb)
{
    static const ULONG timing_registers[PB_TIMING] = {
        HTOTAL_B, HTOTAL_B + 4, HTOTAL_B + 8, VTOTAL_B, VTOTAL_B + 4, VTOTAL_B + 8,
    };
    const struct pb_mode *m = &pb->mode;
    BOOLEAN scaled = m->width != pb->width || m->height != pb->height;
    ULONG picture = m->width * pb->height / m->height, border = 0;

    if (scaled && !m->stretched && picture < pb->width)
        border = ((pb->width - picture) / 2 + 1) & ~1u;
    for (ULONG i = 0; i < PB_TIMING; i++)
        wr(pb, timing_registers[i], pb->timing[i]);
    wr(pb, HTOTAL_B, pb->timing[0] - 2 * border);
    wr(pb, HTOTAL_B + 4, pb->timing[1] - (border << 16 | border));
    wr(pb, HTOTAL_B + 8, pb->timing[2] - (border << 16 | border));
    wr(pb, LVDS, (pb->saved[SAVED_LVDS] & ~LVDS_BORDER) | (border ? LVDS_BORDER : 0));
    wr(pb, PFIT_CONTROL, (pb->saved[SAVED_PFIT] & PFIT_DITHER) | (scaled ? PFIT_SCALE : 0));
    wr(pb, PIPEBSRC, (m->width - 1) << 16 | (m->height - 1));
    wr(pb, DSPBPOS, 0);
    wr(pb, DSPBSIZE, (m->height - 1) << 16 | (m->width - 1));
}

static void pipe_on(struct pb_adapter *pb)
{
    wr(pb, PIPEBCONF, (pb->saved[SAVED_PIPECONF] & ~PIPECONF_PLANES_OFF) | ENABLE);
    (void)rd(pb, PIPEBCONF);
    stall_ms(20);
}

/* From whatever the firmware shows, or nothing after a sleep, to our mode. */
static NTSTATUS light(struct pb_adapter *pb)
{
    ULONG plane_a;

    wr(pb, VDC_IER, 0);
    if (!dark(pb)) {
        panel_power(pb, TRUE);
        return STATUS_IO_TIMEOUT;
    }
    wr(pb, VGACNTRL, pb->saved[SAVED_VGA] | ENABLE); /* the bit turns the VGA plane off */
    plane_a = rd(pb, DSPACNTR);
    if (plane_a & ENABLE) { /* only then may its base be read */
        wr(pb, DSPACNTR, plane_a & ~ENABLE);
        wr(pb, DSPABASE, rd(pb, DSPABASE));
    }
    wr(pb, LVDS, pb->saved[SAVED_LVDS] & ~LVDS_BORDER);
    if (!(rd(pb, DPLL_B) & ENABLE)) {
        wr(pb, FPB0, pb->saved[SAVED_FP0]);
        wr(pb, FPB1, pb->saved[SAVED_FP1]);
        for (int i = 0; i < 2; i++) { /* the second store follows the lock */
            wr(pb, DPLL_B, pb->saved[SAVED_DPLL]);
            (void)rd(pb, DPLL_B);
            stall_ms(1);
        }
    }
    mode_store(pb);
    wr(pb, DSPARB, 0x1d9c); /* the FIFO split and priority of the overlay's docs, as Linux */
    wr(pb, G_DEBUG, rd(pb, G_DEBUG) | 1u << 11);
    pipe_on(pb);
    wr(pb, HWSTAM, ~0u);
    wr(pb, PIPEBSTAT, PIPESTAT_VBLANK_ENABLE | 0xffff);
    wr(pb, VDC_IIR, ~0u);
    wr(pb, VDC_IMR, ~(PB_IRQ_VBLANK | PB_IRQ_SGX | PB_IRQ_MSVDX));
    pb->base_before = pb->base;
    pb->base_late = FALSE;
    pb->lit = TRUE;
    plane_update(pb);
    pb_display_irq(pb, 0, TRUE); /* what was on before a sleep */
    for (ULONG i = 0; i < 3; i++)
        wr(pb, PP_CONTROL + 4 + i * 4, pb->saved[SAVED_PP_DELAYS + i]);
    return panel_power(pb, TRUE) ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
}

/* Stolen pages at their own place, then the segment's pages, or the scratch page. */
static void gtt_init(struct pb_adapter *pb)
{
    ULONG stolen = pb->stolen_bytes >> PAGE_SHIFT, got;
    USHORT gmch;

    /* The table is on after the video BIOS, but not after every wake. */
    if (NT_SUCCESS(pb->dxgk.DxgkCbReadDeviceSpace(pb->dxgk.DeviceHandle, DXGK_WHICHSPACE_CONFIG,
                                                  &gmch, CONFIG_GMCH, sizeof(gmch), &got)) &&
        got == sizeof(gmch) && gmch != 0xffff) {
        gmch |= GMCH_ENABLE;
        pb->dxgk.DxgkCbWriteDeviceSpace(pb->dxgk.DeviceHandle, DXGK_WHICHSPACE_CONFIG, &gmch,
                                        CONFIG_GMCH, sizeof(gmch), &got);
    }
    wr(pb, PGETBL_CTL, pb->saved[SAVED_PGETBL] | 1);
    (void)rd(pb, PGETBL_CTL);
    for (ULONG i = 0; i < stolen; i++) {
        ULONG pfn = (pb->stolen_pa >> PAGE_SHIFT) + i;
        pb_gtt_store(pb, i, 1, &pfn);
    }
    for (ULONG i = stolen; i < pb->aperture_bytes >> PAGE_SHIFT; i++)
        pb_gtt_store(pb, i, 1, pb->pfn[i] ? &pb->pfn[i] : NULL);
}

/* The running timing around the panel's own size. The firmware shows a smaller picture between
 * equal borders and counts from the picture's corner, so each sync moves by one border. */
static NTSTATUS panel_timing(struct pb_adapter *pb)
{
    const ULONG size[2] = {pb->width, pb->height};

    for (ULONG axis = 0; axis < 2; axis++) {
        ULONG at = axis ? VTOTAL_B : HTOTAL_B, total = rd(pb, at), sync = rd(pb, at + 8);
        ULONG shown = (total & 0xfff) + 1, all = (total >> 16 & 0x1fff) + 1;
        ULONG border = (size[axis] - shown) / 2;

        if (shown > size[axis] || (size[axis] - shown) % 2 || all <= size[axis] ||
            (sync & 0x1fff) + border < size[axis] - 1 || (sync >> 16 & 0x1fff) + border >= all) {
            pb_log("the panel is %lux%lu, but axis %lu runs 0x%08lx with sync 0x%08lx\n", pb->width,
                   pb->height, axis, total, sync);
            return STATUS_DEVICE_CONFIGURATION_ERROR;
        }
        pb->timing[axis * 3] = pb->timing[axis * 3 + 1] = (all - 1) << 16 | (size[axis] - 1);
        pb->timing[axis * 3 + 2] = sync + (border << 16 | border);
        *(axis ? &pb->vtotal : &pb->htotal) = all;
    }
    return STATUS_SUCCESS;
}

NTSTATUS pb_display_start(struct pb_adapter *pb)
{
    ULONG table = rd(pb, PGETBL_CTL) & ~0xfffu, lvds = rd(pb, LVDS), pipe = rd(pb, PIPEBCONF);
    ULONG bsm = 0, got = 0;
    PHYSICAL_ADDRESS pa = pb->aperture_pa;
    NTSTATUS status;

    status = pb->dxgk.DxgkCbReadDeviceSpace(pb->dxgk.DeviceHandle, DXGK_WHICHSPACE_CONFIG, &bsm,
                                            CONFIG_STOLEN, sizeof(bsm), &got);
    if (!NT_SUCCESS(status) || got != sizeof(bsm))
        return NT_SUCCESS(status) ? STATUS_DEVICE_CONFIGURATION_ERROR : status;
    bsm &= ~0xfffffu;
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

    if (!(pipe & ENABLE) || (lvds & (ENABLE | LVDS_PIPE_B)) != (ENABLE | LVDS_PIPE_B)) {
        pb_log("the firmware left no panel on pipe B: PIPEBCONF 0x%08lx, LVDS 0x%08lx\n", pipe,
               lvds);
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    for (ULONG i = 0; i < PB_SAVED; i++)
        pb->saved[i] = rd(pb, saved_registers[i]);
    for (ULONG i = 0; i < PB_FLAGS; i++)
        pb->flags[i] = rd(pb, SOFTWARE_FLAGS + i * 4);
    pb_log("firmware: PIPEBCONF %08lx DPLL %08lx FP %08lx LVDS %08lx PFIT %08lx VGA %08lx\n", pipe,
           pb->saved[SAVED_DPLL], pb->saved[SAVED_FP0], lvds, pb->saved[SAVED_PFIT],
           pb->saved[SAVED_VGA]);
    pb_log("firmware: HTOTAL %08lx VTOTAL %08lx SRC %08lx BLC %08lx PP %08lx %08lx PGETBL %08lx\n",
           rd(pb, HTOTAL_B), rd(pb, VTOTAL_B), rd(pb, PIPEBSRC), rd(pb, BLC_PWM_CTL),
           rd(pb, PP_CONTROL), rd(pb, PP_STATUS), pb->saved[SAVED_PGETBL]);
    if (!pb_panel_size(&pb->width, &pb->height)) {
        pb_log("the video BIOS names no panel\n");
        return STATUS_DEVICE_CONFIGURATION_ERROR;
    }
    pb->mode = (struct pb_mode){pb->width, pb->height, FALSE};
    status = panel_timing(pb);
    if (!NT_SUCCESS(status))
        return status;
    pa.QuadPart += pb->cursor_offset;
    status = pb->dxgk.DxgkCbMapMemory(pb->dxgk.DeviceHandle, pa, CURSOR_BYTES, FALSE, FALSE,
                                      MmNonCached, &pb->cursor);
    if (!NT_SUCCESS(status))
        return status;
    pb_log_save(); /* the machine may stop from here on */
    gtt_init(pb);
    status = light(pb);
    pb_log("panel %lux%lu, stolen %lu KiB at 0x%08lx, segment %lu MiB, 0x%08lx\n", pb->width,
           pb->height, pb->stolen_bytes >> 10, bsm, pb->segment_bytes >> 20, status);
    return status;
}

/* Also the way to a blue screen, at any IRQL. The VGA plane shows in the middle of the panel, as in
 * the video BIOS's own 640x480 mode, so the pipe and the panel run on. Windows draws there through
 * the VGA registers alone, whatever graphics mode the firmware left. */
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
    wr(pb, VGACNTRL, (pb->saved[SAVED_VGA] & ~(ENABLE | VGA_PLACE)) | VGA_PIPE_B | VGA_CENTERED);
}

void pb_display_sleep(struct pb_adapter *pb)
{
    if (!pb->lit)
        return;
    pb->lit = FALSE;
    wr(pb, VDC_IER, 0);
    dark(pb);
}

NTSTATUS pb_display_wake(struct pb_adapter *pb)
{
    if (pb->lit)
        return STATUS_SUCCESS;
    /* Windows calls the video BIOS for a blue screen, and it finds its pipe in them. */
    for (ULONG i = 0; i < PB_FLAGS; i++)
        wr(pb, SOFTWARE_FLAGS + i * 4, pb->flags[i]);
    gtt_init(pb);
    return light(pb);
}

NTSTATUS pb_display_mode(struct pb_adapter *pb, const struct pb_mode *mode)
{
    BOOLEAN resized = mode->width != pb->mode.width || mode->height != pb->mode.height, changed;

    if (!resized && mode->stretched == pb->mode.stretched)
        return STATUS_SUCCESS;
    if (!pb->lit) { /* asleep: the wake sets it */
        pb->mode = *mode;
        if (resized)
            pb->stride = 0;
        return STATUS_SUCCESS;
    }
    /* The SGX runs on, so its interrupt stays as it is. */
    pb->lit = FALSE;
    pb_display_irq(pb, PB_IRQ_VBLANK, FALSE);
    changed = dark(pb);
    if (changed) {
        pb->mode = *mode;
        if (resized)
            pb->stride = 0;
        mode_store(pb);
        pipe_on(pb);
    }
    pb->lit = TRUE;
    plane_update(pb);
    pb_display_vsync(pb, pb->vsync);
    pb_log("mode %lux%lu%s, 0x%08lx\n", mode->width, mode->height,
           mode->stretched ? " stretched" : "", changed ? 0 : STATUS_IO_TIMEOUT);
    return panel_power(pb, TRUE) && changed ? STATUS_SUCCESS : STATUS_IO_TIMEOUT;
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
    pb->vsync = enable;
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
    ULONG at = pb->height;
    KIRQL irql;

    /* A stopped pipe's register stops the machine: no pause between the question and the read, which
     * pb_display_mode's wait before the stop outlasts. */
    KeRaiseIrql(HIGH_LEVEL, &irql);
    if (pb->lit)
        at = rd(pb, PIPEBDSL) & 0x1fff;
    KeLowerIrql(irql);
    *blank = at >= pb->height;
    *line = *blank ? pb->mode.height - 1 : at * pb->mode.height / pb->height;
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
                 x < (INT)pb->mode.width && y < (INT)pb->mode.height;

    if (on)
        pb->cursor_position = sign_magnitude(y) << 16 | sign_magnitude(x);
    if (pb->lit)
        cursor_store(pb, on);
}
