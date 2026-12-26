/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* Register access. The test's model of the chip has a header of this name before it. */
#ifndef SGX_MMIO_H
#define SGX_MMIO_H
#define readl(at) (*(const volatile uint32_t *)(at))
#define writel(value, at) ((void)(*(volatile uint32_t *)(at) = (value)))
#endif
