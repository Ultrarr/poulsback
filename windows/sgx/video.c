// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
/* The video decoder under kernel/video: its permission, its interrupt's route and its start. */
#include "client.h"
#include "poulsback_video.h"
#include "poulsback_video_uapi.h"
#include "psb_drv.h"

static bool started; /* else nothing touches its registers */
static DEFINE_SPINLOCK(route_lock);
static void (*route)(void *context, bool open);
static void *route_context;
static bool route_open;

/* Poulsbo has no switch for it, and the first use asks for the power before all else. */
int psb_msvdx_power(struct drm_device *dev, bool on)
{
    (void)dev;
    return on && !started ? -ENODEV : 0;
}

/* Closed, no handler runs any more: it holds the lock. */
void psb_msvdx_irq(struct drm_psb_private *p, bool on)
{
    unsigned long flags;

    (void)p;
    spin_lock_irqsave(&route_lock, flags);
    route_open = on;
    route(route_context, on);
    spin_unlock_irqrestore(&route_lock, flags);
}

/* The source first: an event after the service then interrupts again. */
void sgx_video_service(void)
{
    unsigned long flags;

    spin_lock_irqsave(&route_lock, flags);
    if (route_open) {
        route(route_context, true);
        poulsback_video_irq(&sgx_device);
    }
    spin_unlock_irqrestore(&route_lock, flags);
}

bool sgx_video(void)
{
    struct poulsback_video_info info = {.abi = POULSBACK_VIDEO_ABI};

    return started && !poulsback_video_info_ioctl(&sgx_device, &info, NULL) &&
           (info.caps & POULSBACK_VIDEO_CAP_FW_READY);
}

bool sgx_video_start(void (*to)(void *context, bool open), void *context)
{
    route = to;
    route_context = context;
    started = true;
    poulsback_video_debugfs_init(&sgx_device);
    return sgx_video(); /* the first question boots it */
}

void sgx_video_stop(void)
{
    if (started && !poulsback_video_unload(&sgx_device))
        pr_err("the video decoder is on hold until the machine restarts\n");
    started = false;
}
