/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* SPDX-License-Identifier: MIT */
/* The Linux calls of the poulsback Gallium driver that Windows lacks. The build includes this file
 * first in every source of the driver (meson.build), so the calls below reach pbdrm.c. A descriptor
 * that pbdrm.c did not make goes on to the C runtime. */
#ifndef PBDRM_POSIX_H
#define PBDRM_POSIX_H
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <sched.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifndef O_CLOEXEC
#define O_CLOEXEC _O_NOINHERIT
#endif
#define F_DUPFD_CLOEXEC 1030
#ifndef ESTALE
#define ESTALE 116
#endif

/* winpthreads waits by this clock only */
#undef CLOCK_MONOTONIC
#define CLOCK_MONOTONIC CLOCK_REALTIME
#define secure_getenv(name) getenv(name) /* no set-user-ID programs */
/* A DLL has no build id in a note, so the driver keeps no shader cache on disk. */
#define build_id_find_nhdr_for_addr(address) ((const struct build_id_note *)NULL)
#define build_id_length(note) 0u
#define build_id_data(note) ((const uint8_t *)NULL)

int pbdrm_open(const char *path, int flags, ...);
int pbdrm_close(int fd);
int pbdrm_duplicate(int fd, int command, int from);
int pbdrm_is_device(int fd);
/* struct stat is the including file's own form of it */
static inline int pbdrm_stat(int fd, struct stat *s)
{
    *s = (struct stat){.st_mode = pbdrm_is_device(fd) ? S_IFCHR : S_IFREG};
    return 0;
}
#undef fstat
#define open(...) pbdrm_open(__VA_ARGS__)
#define close(fd) pbdrm_close(fd)
#define fcntl(fd, command, from) pbdrm_duplicate(fd, command, from)
#define fstat(fd, s) pbdrm_stat(fd, s)
#endif
