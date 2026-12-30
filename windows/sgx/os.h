/* SPDX-License-Identifier: GPL-2.0-only */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* What the SGX part needs from the system under it: os_nt.c is the Windows kernel, test/os_test.c a
 * Win32 process. "Raised" is DISPATCH_LEVEL: nothing raised sleeps. Sizes are bytes, times
 * nanoseconds unless named, and physical addresses are below 4 GiB. */
#ifndef SGX_OS_H
#define SGX_OS_H
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Nonpaged and zeroed; free may be raised. A size of whole pages starts on a page. */
void *os_alloc(size_t bytes);
void os_free(void *memory);
uint32_t os_physical(const void *address);
uint64_t os_memory(void); /* the machine's */
/* clflush over the range, with fences. */
void os_flush(const void *address, size_t bytes);

struct os_spin {
    uintptr_t word;
};
/* Raises. The result goes to the matching unlock; locks nest and are not taken twice. */
unsigned os_spin_lock(struct os_spin *lock);
void os_spin_unlock(struct os_spin *lock, unsigned level);
/* Raised sections that were running when it is called have ended when it returns. */
unsigned os_raise(void);
void os_lower(unsigned level);
void os_raised_sections_end(void);

/* Nothing of the system's own is behind one: it ends with its memory. Not raised, except set. AUTO: one wait consumes the signal. */
struct os_event {
    void *words[4];
};
void os_event_init(struct os_event *event, bool automatic);
void os_event_set(struct os_event *event);
void os_event_reset(struct os_event *event);
/* MS: os_forever, or how long; false after a timeout. */
#define OS_FOREVER 0xffffffffu
bool os_event_wait(struct os_event *event, uint32_t ms);

/* A thread above the ordinary ones. RUN returns to end it; join waits for that and frees it. */
struct os_thread;
struct os_thread *os_thread_start(void (*run)(void *), void *context);
void os_thread_join(struct os_thread *thread);

/* Every wait and limit: it moves with the clock interrupt, so it may be a step behind. */
#define OS_NOW_STEP 15625000u
uint64_t os_now(void);
/* For polls that need finer steps. Windows may add a turn of the timer, 43 seconds, to it by mistake. */
uint64_t os_now_fine(void);
void os_stall(uint32_t us);
void os_sleep(uint32_t us);
void os_log(const char *format, ...);
int os_format(char *to, size_t room, const char *format, va_list args);

/* Zeroed pages outside the pool for a client's buffer. write_combined: every view of them is. */
struct os_pages;
struct os_pages *os_pages_alloc(uint32_t count, bool write_combined);
void os_pages_free(struct os_pages *pages); /* with no view left */
uint32_t os_pages_physical(const struct os_pages *pages, uint32_t index);
/* The kernel's view, made at the first call and kept; raised once made. NULL: no room. */
void *os_pages_kernel(struct os_pages *pages);
/* A writable view in the current process, which must also unmap it. */
void *os_pages_map(struct os_pages *pages);
void os_pages_unmap(struct os_pages *pages, void *view);

uint32_t os_process(void);
/* The user-mode event HANDLE of the current process; NULL when it is none. set may be raised. */
void *os_user_event(uint32_t handle);
void os_user_event_set(void *event);
void os_user_event_put(void *event);
#endif
