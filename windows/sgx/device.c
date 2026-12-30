// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
/* The device under the engine: the SGX's reset, its interrupt and its one claim. The register
 * sequences are those of the Linux driver's psb_drv.c (docs/hardware/platforms.md). */
#include "client.h"
#include "poulsback_engine.h"
#include "poulsback_errsite.h"
#include "poulsback_metrics.h"
#include "poulsback_sgx_regs.h"
#include "poulsback_teardown.h"
#include "poulsback_transition.h"
#include "poulsback_video.h"
#include "poulsback_vm_layout.h"
#include "psb_drv.h"
#include "sgx535_engine121.h"
#include "sgx535_engine_irq.h"
#include "sgx535_source_epoch.h"

#define SGX_OFFSET 0x40000u
#define REG_PDS_EXEC_BASE 0x0ab8u
#define REG_BIF_CTRL 0x0c00u
#define REG_BIF_INT_STAT 0x0c04u
#define REG_BIF_BANK0 0x0c78u
#define REG_BIF_BANK1 0x0c7cu
#define REG_BIF_BASE0 0x0c84u
#define REG_TWOD_REQ_BASE 0x0c88u
#define REG_3D_REQ_BASE 0x0cacu
#define BIF_PAUSE 0x2u
#define BIF_CLEAR_FAULT 0x10u
#define BIF_BYPASS 0x1ff00u /* requesters around the MMU */
#define BIF_FAULT_MASK 0x3fffu
#define RESET_ALL 0x7fu
#define RECOVERY_MS 3000u /* longer than any recovery that succeeds */

static struct device sgx_parent;
static struct drm_psb_private sgx_private;
static struct drm_minor sgx_minor = {.debugfs_root = &sgx_minor};
struct drm_device sgx_device = {
    .dev_private = &sgx_private,
    .dev = &sgx_parent,
    .primary = &sgx_minor,
    .filelist = LIST_HEAD_INIT(sgx_device.filelist),
};
static struct page *directory; /* context 0's before the engine: nothing is mapped */
static bool powered, claimed;
static bool halted; /* for good: the core stays in reset */
static int sleep_error;

static u32 get(u32 reg)
{
    return readl(sgx_private.sgx_reg + reg);
}

/* Written once read back. */
static void put(u32 value, u32 reg)
{
    writel(value, sgx_private.sgx_reg + reg);
    (void)get(reg);
}

/* ---- power and reset ---- */
static void bif_reset(void)
{
    u32 ctrl;

    put(0, REG_BIF_BANK0);
    put(0, REG_BIF_BANK1);
    ctrl = get(REG_BIF_CTRL) & ~(BIF_BYPASS | BIF_CLEAR_FAULT);
    put(ctrl, REG_BIF_CTRL);
    /* The BIF pauses before the reset, and a pending fault is cleared while it does. */
    put(ctrl | BIF_PAUSE, REG_BIF_CTRL);
    udelay(10);
    if (get(REG_BIF_INT_STAT) & BIF_FAULT_MASK) {
        put(ctrl | BIF_PAUSE | BIF_CLEAR_FAULT, REG_BIF_CTRL);
        udelay(10);
        put(ctrl | BIF_PAUSE, REG_BIF_CTRL);
        udelay(10);
        sgx_private.bif_reset_fault_clears++;
    }
    put(RESET_ALL, REG_SOFT_RESET);
    usleep_range(1000, 2000);
    put(0, REG_SOFT_RESET);
    put(get(REG_BIF_CTRL) | BIF_CLEAR_FAULT, REG_BIF_CTRL);
    usleep_range(1000, 2000);
    put(get(REG_BIF_CTRL) & ~(BIF_CLEAR_FAULT | BIF_PAUSE), REG_BIF_CTRL);
    put(POULSBACK_VM_TWOD_REQ_BASE, REG_TWOD_REQ_BASE);
}

/* Poulsbo has no switch for the core's power: on is its reset. */
int psb_sgx_restore(struct drm_device *dev)
{
    (void)dev;
    if (READ_ONCE(halted))
        return POULSBACK_ERRSITE(-EIO);
    bif_reset();
    put((u32)page_to_phys(directory), REG_BIF_BASE0);
    put(POULSBACK_VM_PDS_EXEC_BASE, REG_PDS_EXEC_BASE);
    put(POULSBACK_VM_3D_REQ_BASE, REG_3D_REQ_BASE);
    /* The halt may have come while this ran. */
    if (READ_ONCE(halted)) {
        put(RESET_ALL, REG_SOFT_RESET);
        return POULSBACK_ERRSITE(-EIO);
    }
    sgx_memory_report("a reset of the core");
    return 0;
}

int psb_sgx_power(struct drm_device *dev, bool on)
{
    const int ret = on ? psb_sgx_restore(dev) : 0;
    const unsigned long flags = sgx535_engine_irq_lock();

    powered = on && !halted;
    sgx535_engine_irq_unlock(flags);
    return ret;
}

/* ---- interrupts ---- */
bool sgx_service(void)
{
    const unsigned long flags = sgx535_engine_irq_lock();
    const bool served = powered;

    if (served) {
        const u32 status = get(REG_EVENT_STATUS), status2 = get(REG_EVENT_STATUS2);

        if (!sgx535_engine_irq_route_locked(&sgx_device, status, status2)) {
            /* no engine: only acknowledged */
            put(status, REG_HOST_CLEAR);
            put(status2, REG_HOST_CLEAR2);
        }
    }
    sgx535_engine_irq_unlock(flags);
    return served;
}

/* ---- the claim: one engine, which a loss keeps ---- */
int sgx535_epoch_executor_claim(struct drm_device *dev)
{
    (void)dev;
    if (claimed)
        return -EBUSY;
    claimed = true;
    return 0;
}

void sgx535_epoch_executor_release(struct drm_device *dev)
{
    (void)dev;
    claimed = false;
}

void sgx535_epoch_lost(struct drm_device *dev, u32 reason)
{
    drm_err(dev, "the SGX is lost (reason %u)\n", reason);
}

/* ---- without framebuffers of the 3D engine and debug categories ---- */
void poulsback_framebuffer_counts(u32 counts[5])
{
    memset(counts, 0, 5u * sizeof(*counts));
}

bool sgx535_metrics_active, sgx535_engine_active;
bool sgx535_debug_on(u32 categories)
{
    (void)categories;
    return false;
}

void poulsback_transition_note(u32 kind, u32 job, u32 aux)
{
    (void)kind, (void)job, (void)aux;
}

void poulsback_transitions_alloc(void)
{
}

void poulsback_errsite_note(struct poulsback_errsite *site)
{
    atomic64_inc_return(&site->hits);
}

/* ---- start and stop ---- */
static void clock_gating(void)
{
    for (u32 i = 0; i < POULSBACK_TEARDOWN_CLOCK_GATING_WRITES; i++)
        put(poulsback_teardown_clock_gating[i].value, poulsback_teardown_clock_gating[i].offset);
}

bool sgx_start(void *regs)
{
    sgx_private.sgx_reg = (u8 *)regs + SGX_OFFSET;
    sgx_private.vdc_reg = regs;
    sgx_private.vdc_phys_start = (uintptr_t)regs;
    if (halted || get(REG_CORE_ID) != SGX535_ENGINE121_CORE_ID || !kpi_start())
        return false;
    directory = alloc_page(GFP_KERNEL);
    if (!directory) {
        kpi_stop();
        return false;
    }
    clflush_cache_range(page_address(directory), PAGE_SIZE);
    clock_gating();
    psb_sgx_power(&sgx_device, true);
    return true;
}

void sgx_sleep(void)
{
    poulsback_video_sleep_prepare(&sgx_device);
    sleep_error = poulsback_engine_sleep_prepare(&sgx_device);
    if (!sleep_error)
        sleep_error = poulsback_engine_sleep_suspend(&sgx_device);
    psb_sgx_power(&sgx_device, false);
}

/* The order of the Linux driver's resume. */
bool sgx_wake(void)
{
    if (!sleep_error) {
        clock_gating();
        sleep_error = psb_sgx_power(&sgx_device, true);
    }
    poulsback_engine_sleep_resume(&sgx_device, sleep_error);
    poulsback_engine_sleep_complete(&sgx_device);
    poulsback_video_sleep_resume(&sgx_device, 0);
    poulsback_video_sleep_complete(&sgx_device);
    return !sleep_error;
}

void sgx_halt(void)
{
    const unsigned long flags = sgx535_engine_irq_lock();

    put(get(REG_BIF_CTRL) | BIF_PAUSE, REG_BIF_CTRL);
    put(RESET_ALL, REG_SOFT_RESET);
    powered = false;
    WRITE_ONCE(halted, true);
    sgx535_engine_irq_unlock(flags);
    pr_err("the SGX stays in reset\n");
}

bool sgx_stop(void)
{
    sgx_video_stop();
    poulsback_engine_unload(&sgx_device);
    psb_sgx_power(&sgx_device, false);
    kpi_stop();
    if (claimed)
        return false;
    __free_page(directory);
    sgx_surfaces_end();
    return true;
}

bool sgx_halted(void)
{
    return READ_ONCE(halted);
}

bool sgx_lost(void)
{
    return sgx_halted() || poulsback_engine_lost(&sgx_device);
}

bool sgx_gone(void)
{
    return sgx_lost() && (!sgx_lets_go() || sgx_halted());
}

bool sgx_lets_go(void)
{
    /* The engine exists: its loss held the space. It answers an error once it gave the core up. */
    for (u32 ms = 0; ms < RECOVERY_MS && !sgx_halted() && sgx_lost() &&
                     !IS_ERR(poulsback_engine_get(&sgx_device));
         ms += 10)
        msleep(10);
    return sgx_halted() || !sgx_lost();
}

void sgx_report(void)
{
    kpi_reports();
}
