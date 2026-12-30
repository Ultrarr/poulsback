/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* Register access goes to the model. */
#ifndef SGX_MMIO_H
#define SGX_MMIO_H
uint32_t model_read(const volatile void *at);
void model_write(uint32_t value, volatile void *at);
#define readl model_read
#define writel model_write
#endif
