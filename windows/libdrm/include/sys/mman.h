/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* SPDX-License-Identifier: MIT */
#ifndef PBDRM_MMAN_H
#define PBDRM_MMAN_H
#include <stddef.h>
#include <stdint.h>
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define MAP_SHARED 1
#define MAP_FAILED ((void *)-1)
/* A whole buffer object, at any address. */
void *pbdrm_map(int fd, size_t size, uint64_t offset);
int pbdrm_unmap(void *address, size_t size);
#define mmap(address, size, protection, flags, fd, offset) pbdrm_map(fd, size, offset)
#define munmap(address, size) pbdrm_unmap(address, size)
#endif
