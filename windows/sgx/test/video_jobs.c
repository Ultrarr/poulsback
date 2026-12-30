// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
/* Video jobs for sgx_test.c, as the Linux driver's ioctl takes them. */
#include "../client.h"
#include "poulsback_video.h"
#include "poulsback_video_uapi.h"

int test_video_submit(struct sgx_client *c, struct poulsback_video_submit *args);
int test_video_end(struct sgx_client *c, unsigned target);

int test_video_submit(struct sgx_client *c, struct poulsback_video_submit *args)
{
    const int ret = poulsback_video_submit_ioctl(&sgx_device, args, &c->file);

    return ret ? ret : 1;
}

int test_video_end(struct sgx_client *c, unsigned target)
{
    struct drm_gem_object *obj = sgx_buffer_find(c, target);
    struct ww_acquire_ctx acquire;
    struct dma_fence *last = NULL;
    int ret = 0;

    drm_gem_lock_reservations(&obj, 1, &acquire);
    if (obj->resv->count)
        last = dma_fence_get(obj->resv->entry[obj->resv->count - 1u].fence);
    drm_gem_unlock_reservations(&obj, 1, &acquire);
    for (u32 ms = 0; last && ms < 5000 && !dma_fence_is_signaled(last); ms++)
        msleep(1);
    if (last && dma_fence_is_signaled(last))
        ret = last->error ? last->error : 1;
    dma_fence_put(last);
    return ret;
}
