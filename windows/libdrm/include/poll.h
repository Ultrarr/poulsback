/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* SPDX-License-Identifier: MIT */
#ifndef PBDRM_POLL_H
#define PBDRM_POLL_H
#define POLLIN 1
#define POLLERR 8
#define POLLNVAL 32
struct pollfd {
    int fd;
    short events, revents;
};
int pbdrm_poll(struct pollfd *fds, unsigned count, int timeout_ms);
#define poll(fds, count, timeout) pbdrm_poll(fds, count, timeout)
#endif
