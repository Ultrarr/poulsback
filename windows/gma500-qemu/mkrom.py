#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Append a Video BIOS Table (the panel's mode) to a VGA BIOS built for 8086:8108.

usage: mkrom.py vgabios.bin out.rom
"""

import struct
import sys

# The VAIO P panel; blanking values are ordinary reduced-blanking ones, not read from a panel.
W, H, HBLANK, VBLANK, HZ = 1600, 768, 160, 23, 60


def timing():
    clock = (W + HBLANK) * (H + VBLANK) * HZ // 10000  # 10 kHz units
    return struct.pack(
        "<H16B",
        clock,
        W & 0xFF,
        HBLANK & 0xFF,
        (HBLANK >> 8) | (W >> 8) << 4,
        H & 0xFF,
        VBLANK & 0xFF,
        (VBLANK >> 8) | (H >> 8) << 4,
        48,
        32,
        6 | 3 << 4,  # sync offsets and widths; high bits zero
        0,
        0xD5,
        0x66,
        0,
        0,
        0,
        0x18,
    )


def block(ident, data):
    return struct.pack("<BH", ident, len(data)) + data


def vbt():
    fp = struct.pack("<HH", W, H) + bytes(40) + b"\xff\xff"
    entry = fp + timing() + bytes(10)
    sections = block(40, bytes([0, 0, 0x20, 0]))
    sections += block(42, entry * 16)
    # Backlight: one entry size byte, then PWM type 2 at 200 Hz for panel 0.
    sections += block(43, b"\x06" + struct.pack("<BHBBB", 2, 200, 0, 0, 0) * 16)
    head = 16 + 6
    bdb = b"BIOS_DATA_BLOCK " + struct.pack("<HHH", 134, head, head + len(sections)) + sections
    size = 48 + len(bdb)
    top = b"$VBT GMA500 QEMU    " + struct.pack("<HHHBBI4I", 100, 48, size, 0, 0, 48, 0, 0, 0, 0)
    blob = bytearray(top + bdb)
    blob[26] = -sum(blob) & 0xFF
    return bytes(blob)


def main():
    rom = bytearray(open(sys.argv[1], "rb").read())
    assert rom[:2] == b"\x55\xaa"
    rom += vbt()
    rom += bytes(-len(rom) % 512)
    rom[2] = len(rom) // 512
    pcir = struct.unpack_from("<H", rom, 0x18)[0]
    assert rom[pcir : pcir + 4] == b"PCIR"
    struct.pack_into("<HH", rom, pcir + 4, 0x8086, 0x8108)
    struct.pack_into("<H", rom, pcir + 16, len(rom) // 512)
    rom[6] = 0
    rom[6] = -sum(rom) & 0xFF
    open(sys.argv[2], "wb").write(rom)


main()
