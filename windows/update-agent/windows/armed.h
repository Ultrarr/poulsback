/*
 * SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
 * SPDX-License-Identifier: MIT
 *
 * One start per permission, for a driver that Windows loads by itself at boot. The DWORD value
 * PERMISSION in the driver's service key is 1 for one start; driver_armed() clears it on the disk
 * before the driver touches anything. After a crash the next boot finds it cleared and the driver refuses to
 * start, so Windows comes up without it. A driver that has proved itself gets a 2, which stays.
 */
#include <ntddk.h>

static BOOLEAN driver_armed(PUNICODE_STRING registry_path, const WCHAR *permission)
{
    UNICODE_STRING name;
    OBJECT_ATTRIBUTES at;
    HANDLE key;
    ULONG size = 0, zero = 0;
    union {
        KEY_VALUE_PARTIAL_INFORMATION info;
        UCHAR space[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
    } value;
    RtlInitUnicodeString(&name, permission);
    InitializeObjectAttributes(&at, registry_path, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL,
                               NULL);
    if (!NT_SUCCESS(ZwOpenKey(&key, KEY_QUERY_VALUE | KEY_SET_VALUE, &at)))
        return FALSE;
    const BOOLEAN armed =
        NT_SUCCESS(ZwQueryValueKey(key, &name, KeyValuePartialInformation, &value, sizeof(value),
                                   &size)) &&
        value.info.Type == REG_DWORD && value.info.DataLength == sizeof(ULONG) &&
        *(ULONG *)value.info.Data &&
        (*(ULONG *)value.info.Data == 2 ||
         (NT_SUCCESS(ZwSetValueKey(key, &name, 0, REG_DWORD, &zero, sizeof(zero))) &&
          NT_SUCCESS(ZwFlushKey(key))));
    ZwClose(key);
    return armed;
}
