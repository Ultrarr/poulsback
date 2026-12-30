/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* Register access by ntoskrnl's functions, as in the rest of the .sys: its test replaces them. */
#ifndef SGX_MMIO_H
#define SGX_MMIO_H
__declspec(dllimport) unsigned long __stdcall READ_REGISTER_ULONG(const volatile unsigned long *at);
__declspec(dllimport) void __stdcall WRITE_REGISTER_ULONG(volatile unsigned long *at,
                                                          unsigned long value);
#define readl(at) ((uint32_t)READ_REGISTER_ULONG((const volatile unsigned long *)(at)))
#define writel(value, at) WRITE_REGISTER_ULONG((volatile unsigned long *)(at), value)
#endif
