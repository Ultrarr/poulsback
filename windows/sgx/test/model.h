/* SPDX-License-Identifier: GPL-2.0-or-later */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
#ifndef SGX_MODEL_H
#define SGX_MODEL_H
#include <stdbool.h>
#include <stdint.h>
uint32_t model_read(const volatile void *at);
void model_write(uint32_t value, volatile void *at);
/* The registers' BAR. SERVICE runs on the model's own thread for each interrupt. */
void *model_start(void (*service)(void));
/* How many errors of the driver it saw. */
unsigned model_stop(void);
/* The next pass of UNIT (1 TA, 2 raster, 3 2D core, 4 microkernel) hangs or faults. */
void model_fail(unsigned unit, bool fault);
#endif
