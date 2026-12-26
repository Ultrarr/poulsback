#!/bin/sh
# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
# Needs the Debian or Ubuntu packages clang, lld and gcc-mingw-w64-i686.
# /release writes the PE checksum: Windows 7 refuses a driver without one (error 193).
set -eu
cd "$(dirname "$0")"
root=/usr/i686-w64-mingw32
build() {
    name=$1
    shift
    clang --target=i686-w64-windows-gnu -c hello.c -o "$name.o" -O2 -g -gcodeview -Wall \
        -ffreestanding -fno-stack-protector -mno-sse -isystem "$root/include" \
        -isystem "$root/include/ddk" "$@"
    ld.lld -m i386pe "$name.o" -o "$name.sys" --pdb="$name.pdb" -e _DriverEntry@8 \
        --subsystem native --major-subsystem-version 6 --minor-subsystem-version 1 \
        --major-os-version 6 --minor-os-version 1 --image-base 0x10000 \
        --dynamicbase --nxcompat -Xlink=/release -L "$root/lib" -lntoskrnl
    rm "$name.o"
}
build hello
build hello_crash -DHELLO_CRASH
