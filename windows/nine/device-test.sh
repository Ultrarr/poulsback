#!/bin/sh
# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
#
# Direct3D 9 (Gallium Nine) on the GMA 500: the pictures compared with the reference, then speed.
# Run beside nine-device and reference/ in a poulsback desktop session or over SSH; installs nothing.
cd "$(dirname "$0")" || exit 1
mkdir -p pictures
export MESA_SHADER_CACHE_DISABLE=true
{
	uname -r
	timeout 300 ./nine-device device pictures reference
	echo "exit code $?"
	echo "--- kernel messages"
	sudo -n dmesg | grep -iE 'poulsback|drm' | tail -40
} 2>&1 | tee result.txt
tar czf nine-result.tar.gz result.txt pictures
echo "The result is nine-result.tar.gz"
