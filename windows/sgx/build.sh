#!/bin/sh
# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
# usage: sh build.sh OUT            the tests for Wine or 32-bit Windows: OUT/sgx-test.exe and
#                                   OUT/pbsgx.dll, a kernel for the user-mode driver's tests
#        sh build.sh OUT HEADERS    OUT/*.obj for the .sys, with HEADERS made by
#                                   ../miniport/headers.sh; ../miniport/build.sh links them
# Needs gcc-mingw-w64-i686, and clang for the .sys.
# -mrtd: the .sys has one calling convention, that of the graphics headers.
# shellcheck disable=SC2089,SC2090 # KBUILD_MODNAME: the quotes are the compiler's
set -eu
out=$(mkdir -p "$1" && cd "$1" && pwd)
headers=
[ $# -lt 2 ] || headers=$(cd "$2" && pwd)
cd "$(dirname "$0")"
top=../..
linux="$top/kernel/engine/poulsback_context.c $top/kernel/engine/poulsback_submit.c
    $top/kernel/engine/poulsback_scene.c $top/kernel/engine/poulsback_file.c
    $top/kernel/engine/poulsback_twod.c $top/kernel/engine/poulsback_regtable.c
    $top/kernel/engine/poulsback_overlap.c $top/kernel/engine/poulsback_teardown.c
    $top/kernel/engine/poulsback_mk.c $top/kernel/engine/poulsback_engine.c
    $top/kernel/memory/poulsback_vm_layout.c $top/kernel/memory/poulsback_code_check.c
    $top/kernel/video/poulsback_video.c $top/kernel/video/poulsback_msvdx_hw.c
    $top/kernel/video/poulsback_msvdx_fw.c $top/src/video/msvdx_proto.c
    $top/src/video/msvdx_validate.c $top/src/video/msvdx_firmware.c $top/src/video/msvdx_s3.c
    $top/kernel/integration/sgx535_engine_irq.c $top/kernel/gem/poulsback_bo_use.c
    $top/src/raster/sgx535_engine121.c $top/src/raster/sgx535_spm.c
    $top/src/raster/sgx535_2d_encoder.c $top/src/compiler/sgx535_use_code_bank.c"
ours="kpi.c sched.c vm.c bo.c escape.c device.c video.c"

# Every kernel header that the Linux sources name is kpi.h.
forward=$out/include
find $top/kernel $top/include/uapi/poulsback $top/src/raster $top/src/compiler \
    $top/src/video -name '*.[ch]' \
    -exec sed -n 's/^#include <\(\(linux\|asm\|drm\)\/[^>]*\)>.*/\1/p' {} + | sort -u |
    while read -r name; do
        mkdir -p "$forward/${name%/*}"
        echo '#include "kpi.h"' >"$forward/$name"
    done

# The registers of the QEMU model, out of its patch.
sed -n 's/^+//;/^#define PAGE 4096u/,/^\/\* ---- Display registers/p' \
    ../gma500-qemu/qemu-8.2.2-gma500.patch >"$forward/gma500_sgx.inc"

include="-Iinclude -I. -I$forward"
for dir in kernel/engine kernel/memory kernel/gem kernel/compat kernel/debug kernel/integration \
    kernel/source kernel/display kernel/video src/video include/uapi/poulsback src/raster src/compiler windows/include; do
    include="$include -I$top/$dir"
done
common="-std=gnu11 -O2 -g -march=atom -mno-sse -mno-mmx -fno-strict-aliasing -D__KERNEL__
    -DKBUILD_MODNAME=\"poulsback\" -Wall -Wextra -Werror -Wno-unused-parameter
    -Wno-sign-compare -Wno-ignored-qualifiers"

# shellcheck disable=SC2086 # lists of words
if [ -n "$headers" ]; then
    wdk=$headers/microsoft.windows.wdk.x86/c/Include/10.0.26100.0
    sdk=$headers/microsoft.windows.sdk.cpp/c/Include/10.0.26100.0
    kernel="clang --target=i686-pc-windows-msvc $common -gcodeview -mrtd -ffreestanding
        -fno-stack-protector -Wframe-larger-than=1088"
    for source in $ours $linux; do
        name=${source##*/}
        $kernel -Wno-unused-function -Wno-c23-extensions -DPOULSBACK_SELFCHECK=0 -Int $include \
            -c "$source" -o "$out/${name%.c}.obj"
    done
    $kernel -fms-extensions -fms-compatibility-version=19.29 -Wno-deprecated-declarations \
        -Wno-sizeof-array-div -D_X86_=1 -Di386=1 -D_WIN32_WINNT=0x601 -DWINVER=0x601 \
        -DNTDDI_VERSION=0x06010000 -ivfsoverlay "$headers/headers.yaml" -isystem "$wdk/km" \
        -isystem "$wdk/shared" -isystem "$sdk/shared" -isystem "$wdk/km/crt" \
        -c os_nt.c -o "$out/os_nt.obj"
    exit
fi

objects=
# shellcheck disable=SC2086 # lists of words
for source in $ours $linux test/os_test.c test/model.c test/host.c test/timer.c test/sgx_test.c \
    test/video_jobs.c test/picture.c $top/src/video/msvdx_cmd.c; do
    name=${source##*/}
    i686-w64-mingw32-gcc $common -mfpmath=387 -DPOULSBACK_SELFCHECK=1 -Itest/include -Itest \
        $include -c "$source" -o "$out/${name%.c}.o"
    case $name in host.c | timer.c | sgx_test.c | video_jobs.c | picture.c | msvdx_cmd.c) ;; *) objects="$objects $out/${name%.c}.o" ;; esac
done
# shellcheck disable=SC2086 # one word per object
{
    i686-w64-mingw32-gcc -shared -static-libgcc $objects "$out/host.o" -o "$out/pbsgx.dll"
    i686-w64-mingw32-gcc -static-libgcc $objects "$out/timer.o" "$out/sgx_test.o" "$out/video_jobs.o" \
        "$out/picture.o" "$out/msvdx_cmd.o" \
        -o "$out/sgx-test.exe"
}
