/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* SPDX-License-Identifier: MIT */
/* A DRM device made of the poulsback miniport's escapes (poulsback_wddm.h). The user-mode display
 * driver gives the way to the miniport and gets a descriptor for the Gallium driver's screen. */
#ifndef PBDRM_H
#define PBDRM_H
#include <stdbool.h>
#include <stdint.h>

struct pbwddm_command;
struct pbwddm_escape;
struct pbdrm_kernel {
    /* Sends REQUEST and gets the answer in its place. False: it did not arrive. NULL for a device
     * that only tells what it is. */
    bool (*escape)(struct pbdrm_kernel *, struct pbwddm_escape *request);
    /* Sends COMMAND, which runs a job that the miniport has checked, with its ALLOCATIONS. 0 or a
     * negative errno. */
    int (*run)(struct pbdrm_kernel *, const struct pbwddm_command *command,
               const unsigned *allocations, const bool *written, unsigned count);
    /* The CPU's view of an allocation; waits for the jobs that use it. */
    void *(*lock)(struct pbdrm_kernel *, unsigned allocation);
    void (*unlock)(struct pbdrm_kernel *, unsigned allocation);
    uint16_t pci_device;
};

/* A descriptor, or a negative errno. KERNEL is the caller's and outlives the descriptor's last
 * duplicate and every descriptor made from it. */
int pbdrm_device(struct pbdrm_kernel *kernel);
/* A descriptor of the buffer over ALLOCATION, for resource_from_handle; or a negative errno. */
int pbdrm_surface(int fd, unsigned allocation);
int pbdrm_close(int fd);
#endif
