#!/bin/sh
# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
# Builds OUT/poulsback.sys and OUT/poulsback.pdb, and OUT/host.exe, the driver's test for Wine or
# any 32-bit Windows: host.exe poulsback.sys. OUT/d3d9.exe draws through the installed drivers.
# usage: sh build.sh HEADERS OUT, with HEADERS made by headers.sh
# Needs the Debian or Ubuntu packages clang, lld and gcc-mingw-w64-i686 (its libntoskrnl.a).
# -mrtd: the graphics headers leave the calling convention to the compiler's /Gz.
# /release writes the PE checksum: Windows 7 refuses a driver without one (error 193).
set -eu
headers=$(cd "$1" && pwd)
out=$(mkdir -p "$2" && cd "$2" && pwd)
cd "$(dirname "$0")"
wdk=$headers/microsoft.windows.wdk.x86/c/Include/10.0.26100.0
sdk=$headers/microsoft.windows.sdk.cpp/c/Include/10.0.26100.0
compile() {
    clang --target=i686-pc-windows-msvc -c "$1" -o "$2" -O2 -g -gcodeview \
        -march=atom -mno-sse -mno-mmx -mrtd -ffreestanding -fno-stack-protector -fms-extensions \
        -fms-compatibility-version=19.29 -Wall -Wextra -Werror -Wno-ignored-qualifiers \
        -Wno-deprecated-declarations -Wno-sizeof-array-div -D_X86_=1 -Di386=1 \
        -D_WIN32_WINNT=0x601 -DWINVER=0x601 -DNTDDI_VERSION=0x06010000 \
        -DDXGKDDI_INTERFACE_VERSION=0x2005 -ivfsoverlay "$headers/headers.yaml" \
        -isystem "$wdk/km" -isystem "$wdk/shared" -isystem "$sdk/shared" -isystem "$wdk/km/crt"
}
objects=
for name in display driver engine memory vidpn; do
    compile "$name.c" "$out/$name.obj"
    objects="$objects $out/$name.obj"
done
# shellcheck disable=SC2086 # one word per object
ld.lld -m i386pe $objects -o "$out/poulsback.sys" --pdb="$out/poulsback.pdb" -e _DriverEntry@8 \
    --subsystem native --major-subsystem-version 6 --minor-subsystem-version 1 \
    --major-os-version 6 --minor-os-version 1 --image-base 0x10000 --dynamicbase --nxcompat \
    -Xlink=/release -L /usr/i686-w64-mingw32/lib -lntoskrnl -lhal
rm $objects
compile test/host.c "$out/host.obj"
i686-w64-mingw32-gcc "$out/host.obj" -o "$out/host.exe"
rm "$out/host.obj"
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Werror -static test/d3d9.c -o "$out/d3d9.exe" -ld3d9
