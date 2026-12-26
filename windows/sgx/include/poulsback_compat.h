/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* In place of kernel/compat's: kpi.h has one version of every interface. */
#include "kpi.h"
#define dma_fence_enable_signaling dma_fence_enable_sw_signaling
/* No request of poulsback_wddm.h joins fences. */
#define dma_fence_array_create(count, fences, context, seqno)                                      \
    ((void)(fences), (void)(context), (struct dma_fence_array *)NULL)
