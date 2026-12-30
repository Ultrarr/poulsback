/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* What the tests share: kernel.c loads the driver and plays the kernel, dxgkrnl and the chip. */
#ifndef TEST_KERNEL_H
#define TEST_KERNEL_H
#include "../miniport.h"

/* The C library and Win32, without their headers: those collide with the kernel's. */
int __cdecl printf(const char *, ...);
void *__cdecl calloc(SIZE_T, SIZE_T);
void __cdecl free(void *);
__declspec(noreturn) void __cdecl exit(int);
__declspec(dllimport) void *WINAPI VirtualAlloc(void *, SIZE_T, ULONG, ULONG);
__declspec(dllimport) HANDLE WINAPI CreateEventA(void *, BOOL, BOOL, const char *);
__declspec(dllimport) BOOL WINAPI SetEvent(HANDLE);
__declspec(dllimport) ULONG WINAPI WaitForSingleObject(HANDLE, ULONG);
__declspec(dllimport) void WINAPI Sleep(ULONG);

extern int failures, checks;
#define CHECK(x)                                                                                   \
    do {                                                                                           \
        checks++;                                                                                  \
        if (!(x)) {                                                                                \
            failures++;                                                                            \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #x);                                         \
        }                                                                                          \
    } while (0)

/* The panel. */
#define W 1600
#define H 768

/* Where the resources are. */
#define MMIO_PA 0xd0000000u
#define APERTURE_PA 0xc0000000u
#define GTT_PA 0xd0100000u
#define STOLEN_PA 0xbf800000u

/* The chip's registers without the SGX's, its GTT and the page of the cursor. */
extern ULONG regs[(512 << 10) / 4], gtt[PB_GTT_ENTRIES], cursor[64 * 64];
void firmware(ULONG shown_w, ULONG shown_h); /* the registers after the firmware's mode */

extern DRIVER_INITIALIZATION_DATA ddi;
extern HANDLE adapter;
void kernel_start(const char *path); /* loads the driver and adds its device */
void kernel_entry(void);             /* DriverEntry again, as after a restart */
BOOLEAN start(void);                 /* DxgkDdiStartDevice; STARTS counts the good ones */
extern ULONG starts;

/* What the driver reported, the last KERNEL_EVENTS of it. */
#define KERNEL_EVENTS 4096
extern DXGKARGCB_NOTIFY_INTERRUPT_DATA events[KERNEL_EVENTS];
extern volatile LONG event_count;
const DXGKARGCB_NOTIFY_INTERRUPT_DATA *next_event(LONG after);

extern ULONG log_quiet, test_hang, armed, sgx_permission, video_permission; /* the registry's */
#define SGX_DELETED 99u
extern ULONG log_strings;
extern LONG pool_blocks, windows_mapped;
extern LONG counter_jump; /* seconds that the performance counter is ahead */
extern void *(*handle_data)(ULONG handle);
extern NTSTATUS(APIENTRY *vidpn_interface)(const D3DKMDT_HVIDPN, const DXGK_VIDPN_INTERFACE_VERSION,
                                           const DXGK_VIDPN_INTERFACE **);

/* ../../sgx/test/model.h, from another compiler. */
struct kernel_model {
    ULONG(__cdecl *read)(const volatile void *);
    void(__cdecl *write)(ULONG, volatile void *);
    void *(__cdecl *start)(void(__cdecl *)(ULONG sources));
};
void kernel_model(const struct kernel_model *); /* before start() */
extern volatile LONG sgx_line; /* the core holds its interrupt line, whatever clears the identity */
extern volatile LONG sgx_interrupts;
extern HANDLE irq_signal; /* set after a change of either */

/* ../../sgx/test/model.c */
ULONG __cdecl model_read(const volatile void *);
void __cdecl model_write(ULONG, volatile void *);
void *__cdecl model_start(void(__cdecl *)(ULONG sources));
unsigned __cdecl model_stop(void);
void __cdecl model_fail(unsigned unit, int fault);
#endif
