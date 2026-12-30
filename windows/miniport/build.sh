#!/bin/sh
# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
# Builds OUT/poulsback.sys and OUT/poulsback.pdb, and OUT/host.exe, the driver's test for Wine or
# any 32-bit Windows: host.exe poulsback.sys. OUT/d3d9.exe draws through the installed drivers,
# OUT/video.exe has the video decoder paint,
# and OUT/dxva.exe decodes H.264 through the system's dxva2.dll.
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
sh ../sgx/build.sh "$out/sgx" "$headers"
objects="$out/sgx/*.obj"
for name in display driver engine memory sgx vbt video vidpn; do
    compile "$name.c" "$out/$name.obj"
    objects="$objects $out/$name.obj"
done
# The compiler names the kernel's 64-bit divisions without the size of their arguments.
# shellcheck disable=SC2086 # one word per object
ld.lld -m i386pe $objects -o "$out/poulsback.sys" --pdb="$out/poulsback.pdb" -e _DriverEntry@8 \
    --subsystem native --major-subsystem-version 6 --minor-subsystem-version 1 \
    --major-os-version 6 --minor-os-version 1 --image-base 0x10000 --dynamicbase --nxcompat \
    -Xlink=/release -L /usr/i686-w64-mingw32/lib -lntoskrnl -lhal \
    -Xlink=/alternatename:__aulldiv=__aulldiv@16 -Xlink=/alternatename:__aullrem=__aullrem@16
for name in kernel host sgx_host; do
    compile "test/$name.c" "$out/$name.obj"
done
i686-w64-mingw32-gcc -O2 -I"$out/sgx/include" -c ../sgx/test/model.c -o "$out/model.o"
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Werror -D__KERNEL__ -I"$out/sgx/include" -I../sgx/include \
    -I../sgx/test/include -I../include -I../../include/uapi/poulsback -c test/blit.c \
    -o "$out/blit.o"
i686-w64-mingw32-gcc -static-libgcc "$out/kernel.obj" "$out/host.obj" "$out/model.o" \
    "$out/blit.o" -o "$out/host.exe"
i686-w64-mingw32-gcc -shared -static-libgcc test/pbsys.def "$out/kernel.obj" \
    "$out/sgx_host.obj" "$out/model.o" -o "$out/pbsys.dll"
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Werror -static test/d3d9.c -o "$out/d3d9.exe" -ld3d9
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Werror -static test/dxva.c -o "$out/dxva.exe" -ld3d9 \
    -ldxva2 -lole32
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Werror -static test/modes.c -o "$out/modes.exe" -ld3d9 -lgdi32
i686-w64-mingw32-gcc -O2 -Wall -Wextra -Werror -static -D__KERNEL__ -I"$out/sgx/include" \
    -I../sgx/include -I../sgx/test/include -I../include -I../../include/uapi/poulsback \
    -I../../src/video -idirafter "$sdk/shared" test/video.c ../sgx/test/picture.c ../../src/video/msvdx_cmd.c \
    ../../src/video/msvdx_proto.c -o "$out/video.exe" -lgdi32
