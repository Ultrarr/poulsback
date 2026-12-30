/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* What the engine and the decoder take from gma500's psb_drv.h: on Poulsbo the SGX's power is its
 * reset, and nothing switches the decoder's. */
#ifndef SGX_PSB_DRV_H
#define SGX_PSB_DRV_H
#include "kpi.h"
int psb_sgx_power(struct drm_device *dev, bool on);
int psb_sgx_restore(struct drm_device *dev);
#define psb_sgx_has_island(dev) ((void)(dev), false)
#define psb_sgx_island(dev, on) ((void)(dev), (void)(on), 0)

#define IS_PSB(dev) ((void)(dev), true)
#define IS_MRST(dev) ((void)(dev), false)
int psb_msvdx_power(struct drm_device *dev, bool on);
void psb_msvdx_irq(struct drm_psb_private *p, bool on);
#define PSB_INT_ENABLE_R 0x20a0u
#define PSB_INT_IDENTITY_R 0x20a4u
#define PSB_INT_MASK_R 0x20a8u
#define PSB_RVDC32(reg) readl(dev_priv->vdc_reg + (reg))
/* The registers are mapped already. */
#define ioremap(at, bytes) ((void)(bytes), (void *)(at))
#define iounmap(at) ((void)(at))

struct pci_dev {
    u16 device;
    int irq;
};
#define PCI_REVISION_ID 8
#define to_pci_dev(dev) ((void)(dev), &(struct pci_dev){.device = 0x8108})
#define pci_read_config_byte(pci, reg, to) ((void)(pci), *(to) = 0) /* for the log alone */
#define synchronize_irq(irq) ((void)0) /* never called: see irq_enabled */

/* Oak Trail's, which IS_MRST rules out: no register of these is ever read or written. */
#define PSB_WVDC32(value, reg) ((void)(value))
#define PSB_MSVDX_CLOCKGATING 0u
#define MRST_PERF_MODE 0u
#define PSB_PM_SSS 0u
#define PSB_APM_STS 0u
#define PSB_PWRGT_DISPLAY_MASK 0u
#define PSB_PWRGT_VID_DEC_MASK 0u
#define inl(port) ((void)(port), U32_MAX)
#define oaktrail_sleep_supported(dev) ((void)(dev), false)
#define gma_display_get(dev) ((void)(dev), -ENODEV)
#define gma_display_put(dev) ((void)(dev))
#define gma_power_begin(dev, force) ((void)(dev), false)
#define gma_power_end(dev) ((void)(dev))
#endif
