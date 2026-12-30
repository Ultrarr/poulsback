/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* One MPEG-2 picture of 64x64 pixels for the video decoder of the model, which decodes nothing: the
 * commands of its one slice, and what the model paints. */
#ifndef PICTURE_H
#define PICTURE_H
#include <stdbool.h>
#include <stdint.h>

#define PICTURE_ROW 512u
#define PICTURE_BYTES (PICTURE_ROW * 96u) /* enough for each of the three buffers */
#define PICTURE_MESSAGE 8192u             /* where the one render message is among the commands */
#define PICTURE_MESSAGE_BYTES 32u
/* The buffers' GPU addresses. */
bool picture_commands(void *commands, uint32_t commands_at, uint32_t stream_at, uint32_t at);
bool picture_painted(const void *picture);
#endif
