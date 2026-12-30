/* SPDX-License-Identifier: GPL-2.0-or-later */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
#ifndef SGX_MODEL_H
#define SGX_MODEL_H
#include <stdbool.h>
#include <stdint.h>
uint32_t model_read(const volatile void *at);
void model_write(uint32_t value, volatile void *at);
#define MODEL_SGX (1u << 18) /* the display controller's interrupt bits */
#define MODEL_VIDEO (1u << 19)
/* The registers' BAR. SERVICE runs on the model's own thread for each interrupt. */
void *model_start(void (*service)(uint32_t sources));
/* How many errors of the driver it saw. */
unsigned model_stop(void);
/* The next pass of UNIT (1 TA, 2 raster, 3 2D core, 4 microkernel, 5 video decoder) hangs or faults. */
void model_fail(unsigned unit, bool fault);
#endif
