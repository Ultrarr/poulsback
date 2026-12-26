/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* SPDX-License-Identifier: MIT */
#ifndef PBDRM_IOCTL_H
#define PBDRM_IOCTL_H
int pbdrm_ioctl(int fd, unsigned long request, void *data);
#define ioctl(fd, request, data) pbdrm_ioctl(fd, request, data)
#endif
