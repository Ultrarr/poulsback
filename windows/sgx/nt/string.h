/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* The C library's part that the driver uses, for the .sys: from ntoskrnl or os_nt.c. */
#ifndef SGX_STRING_H
#define SGX_STRING_H
#include <stddef.h>
void *__cdecl memcpy(void *to, const void *from, size_t bytes);
void *__cdecl memmove(void *to, const void *from, size_t bytes);
void *__cdecl memset(void *at, int value, size_t bytes);
int __cdecl memcmp(const void *a, const void *b, size_t bytes);
int __cdecl strcmp(const char *a, const char *b);
size_t __cdecl strlen(const char *text);
char *__cdecl strchr(const char *text, int letter);
#endif
