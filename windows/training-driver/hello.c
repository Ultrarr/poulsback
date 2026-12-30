/*
 * SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
 * SPDX-License-Identifier: MIT
 *
 * A first driver for Windows 7 x86: one debugger line when it loads and one when it unloads.
 * It touches no hardware. HELLO_CRASH makes a blue screen on purpose.
 */
#include <ntddk.h>

DRIVER_INITIALIZE DriverEntry;
static DRIVER_UNLOAD HelloUnload;

static VOID NTAPI HelloUnload(PDRIVER_OBJECT driver)
{
    UNREFERENCED_PARAMETER(driver);
    DbgPrint("hello: unloaded\n");
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry_path)
{
    driver->DriverUnload = HelloUnload;
    DbgPrint("hello: loaded, registry path %wZ\n", registry_path);
#ifdef HELLO_CRASH
    /* 0xE2 is MANUALLY_INITIATED_CRASH; 0x535 is easy to find in the dump. */
    KeBugCheckEx(0xE2, 0x535, 1, 2, 3);
#endif
    return STATUS_SUCCESS;
}
