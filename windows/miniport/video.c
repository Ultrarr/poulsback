/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* The video decoder (../sgx/video.c) behind the miniport: its start and its interrupt. It sleeps,
 * wakes and stops with the SGX. */
#include "miniport.h"

/* The decoder closes its source around a reset and a sleep. */
static void route(void *context, bool open)
{
    pb_display_irq(context, PB_IRQ_MSVDX, open);
}

void pb_video_start(struct pb_adapter *pb)
{
    pb->video = pb->sgx && sgx_video_start(route, pb);
    pb_log("the video decoder %s\n", pb->video ? "is ready" : "stays off");
}

/* The source stays off until the DPC serves the decoder. */
BOOLEAN pb_video_interrupt(struct pb_adapter *pb)
{
    if (!pb_display_irq_take(pb, PB_IRQ_MSVDX))
        return FALSE;
    pb_display_irq(pb, PB_IRQ_MSVDX, FALSE);
    InterlockedExchange(&pb->video_event, 1);
    pb->dxgk.DxgkCbQueueDpc(pb->dxgk.DeviceHandle);
    return TRUE;
}

void pb_video_dpc(struct pb_adapter *pb)
{
    if (InterlockedExchange(&pb->video_event, 0))
        sgx_video_service();
}
