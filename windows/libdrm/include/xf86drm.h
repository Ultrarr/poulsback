/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* SPDX-License-Identifier: MIT */
/* The part of libdrm that the poulsback Gallium driver uses. */
#ifndef PBDRM_XF86DRM_H
#define PBDRM_XF86DRM_H
#include "drm.h"
#include <stddef.h>
#include <stdint.h>

#define DRM_NODE_PRIMARY 0
#define DRM_NODE_RENDER 2
#define DRM_BUS_PCI 0
#ifndef DRM_RDWR
#define DRM_RDWR O_RDWR
#endif

typedef struct {
    int name_len;
    char *name;
} drmVersion, *drmVersionPtr;
typedef struct {
    uint16_t domain;
    uint8_t bus, dev, func;
} drmPciBusInfo, *drmPciBusInfoPtr;
typedef struct {
    uint16_t vendor_id, device_id;
} drmPciDeviceInfo, *drmPciDeviceInfoPtr;
typedef struct {
    int bustype;
    union {
        drmPciBusInfoPtr pci;
    } businfo;
    union {
        drmPciDeviceInfoPtr pci;
    } deviceinfo;
} drmDevice, *drmDevicePtr;

drmVersionPtr drmGetVersion(int fd);
void drmFreeVersion(drmVersionPtr version);
int drmGetNodeTypeFromFd(int fd);
int drmGetDevice2(int fd, uint32_t flags, drmDevicePtr *device);
void drmFreeDevice(drmDevicePtr *device);
int drmIoctl(int fd, unsigned long request, void *data);
int drmPrimeHandleToFD(int fd, uint32_t handle, uint32_t flags, int *prime);
int drmPrimeFDToHandle(int fd, int prime, uint32_t *handle);
#endif
