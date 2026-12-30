/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* SPDX-License-Identifier: MIT */
/* Linux's request numbers, for Mesa's copies of the DRM headers. */
#ifndef PBDRM_IOCCOM_H
#define PBDRM_IOCCOM_H
#define _IOC(direction, type, number, size)                                                        \
    (((direction) << 30) | ((unsigned)(size) << 16) | ((unsigned)(type) << 8) | (unsigned)(number))
#define _IO(type, number) _IOC(0u, type, number, 0)
#define _IOW(type, number, form) _IOC(1u, type, number, sizeof(form))
#define _IOR(type, number, form) _IOC(2u, type, number, sizeof(form))
#define _IOWR(type, number, form) _IOC(3u, type, number, sizeof(form))
#endif
