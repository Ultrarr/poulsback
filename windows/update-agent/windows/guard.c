/*
 * SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
 * SPDX-License-Identifier: MIT
 *
 * vaioguard: a blue screen, and with it a restart, "Seconds" after loading. The timer runs in the
 * kernel, so it also ends a frozen desktop. It can't end a processor stopped with interrupts off.
 * There is no unload: nothing calls the timer off.
 */
#include <ntddk.h>

DRIVER_INITIALIZE DriverEntry;
static KTIMER timer;
static KDPC dpc;

static VOID NTAPI expired(PKDPC d, PVOID seconds, PVOID a, PVOID b)
{
    UNREFERENCED_PARAMETER(d);
    UNREFERENCED_PARAMETER(a);
    UNREFERENCED_PARAMETER(b);
    /* 0xE2 = MANUALLY_INITIATED_CRASH; 0x536 tells the guard from the training driver */
    KeBugCheckEx(0xE2, 0x536, (ULONG_PTR)seconds, 0, 0);
}

NTSTATUS NTAPI DriverEntry(PDRIVER_OBJECT driver, PUNICODE_STRING registry_path)
{
    ULONG seconds = 0;
    RTL_QUERY_REGISTRY_TABLE query[2];
    LARGE_INTEGER due;
    UNREFERENCED_PARAMETER(driver);
    RtlZeroMemory(query, sizeof(query));
    query[0].Flags = RTL_QUERY_REGISTRY_DIRECT | RTL_QUERY_REGISTRY_REQUIRED;
    query[0].Name = L"Seconds";
    query[0].EntryContext = &seconds;
    const NTSTATUS status =
        RtlQueryRegistryValues(RTL_REGISTRY_ABSOLUTE, registry_path->Buffer, query, NULL, NULL);
    if (!NT_SUCCESS(status))
        return status;
    if (seconds < 10 || seconds > 100000)
        return STATUS_INVALID_PARAMETER;
    KeInitializeTimer(&timer);
    KeInitializeDpc(&dpc, expired, (PVOID)(ULONG_PTR)seconds);
    due.QuadPart = -10000000LL * seconds;
    KeSetTimer(&timer, due, &dpc);
    return STATUS_SUCCESS;
}
