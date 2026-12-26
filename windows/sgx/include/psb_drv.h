/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* What the engine takes from gma500's psb_drv.h: the SGX's power, which on Poulsbo is its reset. */
#ifndef SGX_PSB_DRV_H
#define SGX_PSB_DRV_H
#include "kpi.h"
int psb_sgx_power(struct drm_device *dev, bool on);
int psb_sgx_restore(struct drm_device *dev);
#define psb_sgx_has_island(dev) ((void)(dev), false)
#define psb_sgx_island(dev, on) ((void)(dev), (void)(on), 0)
#endif
