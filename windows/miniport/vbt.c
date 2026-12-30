/* SPDX-License-Identifier: MIT */
/* SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors */
/* The panel's own size from the table in the video BIOS, as gma500 finds it on such a panel. */
#include "miniport.h"

#define ROM_ADDRESS 0xc0000u
#define ROM_BYTES (64u << 10)
#define VBT_MAGIC 0x54425624u /* "$VBT" */
/* A panel: features, timing, identity. */
#define PANEL_BYTES 74u
#define PANEL_TIMING 46u

enum { BLOCK_OPTIONS = 40, BLOCK_PANELS = 42 };

/* The offsets are the firmware's: one outside the copy reads as 0. */
static ULONG get(const UCHAR *rom, ULONG at, ULONG bytes)
{
    ULONG value = 0;

    if (at > ROM_BYTES - 4)
        return 0;
    RtlCopyMemory(&value, rom + at, bytes);
    return value;
}

/* The contents of a block, or 0. BASE is the block table's start. */
static ULONG find_block(const UCHAR *rom, ULONG base, ULONG id)
{
    ULONG at = base + get(rom, base + 18, 2), end = base + get(rom, base + 20, 2);

    while (at < end && at < ROM_BYTES) {
        if (get(rom, at, 1) == id)
            return at + 3;
        at += 3 + get(rom, at + 1, 2);
    }
    return 0;
}

BOOLEAN pb_panel_size(ULONG *width, ULONG *height)
{
    PHYSICAL_ADDRESS pa = {.QuadPart = ROM_ADDRESS};
    UCHAR *rom = ExAllocatePoolWithTag(NonPagedPool, ROM_BYTES, PB_TAG);
    void *mapped = MmMapIoSpace(pa, ROM_BYTES, MmNonCached);
    ULONG table = 0, base, options, panels, timing;

    *width = *height = 0;
    if (rom && mapped) {
        RtlCopyMemory(rom, mapped, ROM_BYTES);
        while (table < ROM_BYTES && get(rom, table, 4) != VBT_MAGIC)
            table += 4;
        base = table + get(rom, table + 28, 4);
        options = find_block(rom, base, BLOCK_OPTIONS);
        panels = find_block(rom, base, BLOCK_PANELS);
        if (table < ROM_BYTES && options && panels) {
            timing = panels + get(rom, options, 1) * PANEL_BYTES + PANEL_TIMING;
            *width = get(rom, timing + 2, 1) | (get(rom, timing + 4, 1) & 0xf0) << 4;
            *height = get(rom, timing + 5, 1) | (get(rom, timing + 7, 1) & 0xf0) << 4;
        }
    }
    if (mapped)
        MmUnmapIoSpace(mapped, ROM_BYTES);
    if (rom)
        ExFreePoolWithTag(rom, PB_TAG);
    return *width >= 640 && *width <= 2048 && *height >= 480 && *height <= 2048;
}
