/*
 * SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
 * SPDX-License-Identifier: MIT
 *
 * Test driver for the chain. As trial.sys it loads and unloads. TRIAL_CRASH: a blue screen when
 * armed. TRIAL_FREEZE: takes the processor for ever, as a driver stuck in a loop does.
 */
#include "armed.h"

DRIVER_INITIALIZE DriverEntry;
static DRIVER_UNLOAD unload;

static VOID NTAPI unload(PDRIVER_OBJECT driver)
{
    UNREFERENCED_PARAMETER(driver);
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry_path)
{
    driver->DriverUnload = unload;
#if defined(TRIAL_CRASH) || defined(TRIAL_FREEZE)
    if (!driver_armed(registry_path, L"Armed"))
        return STATUS_DEVICE_NOT_READY;
#else
    UNREFERENCED_PARAMETER(registry_path);
#endif
#ifdef TRIAL_CRASH
    KeBugCheckEx(0xE2, 0x535, 1, 2, 3);
#endif
#ifdef TRIAL_FREEZE
    KeSetPriorityThread(KeGetCurrentThread(), HIGH_PRIORITY);
    for (;;)
        YieldProcessor();
#endif
    return STATUS_SUCCESS;
}
