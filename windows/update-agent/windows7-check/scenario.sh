#!/bin/sh
# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
# The exchange disk (exchange.img, the machine's second disk) while the machine is off; needs mtools.
#   sh scenario.sh new JOB_DIRECTORY   put a job there, such as ../jobs/hello
#   sh scenario.sh collect             the next start collects the dump
#   sh scenario.sh show DIRECTORY      the state and the result
set -eu
p=exchange.img@@1M
state() { echo "$1" | mcopy -o -i $p - ::state; }
case $1 in
new)
	mdeltree -i $p ::job 2>/dev/null || true
	mdeltree -i $p ::result 2>/dev/null || true
	mmd -i $p ::job
	mcopy -i $p "$2"/* ::job
	state new ;;
collect) state collect ;;
show)
	mkdir -p "$2"
	mtype -i $p ::state
	mcopy -n -s -i $p '::result/*' "$2/"
	cat "$2/exit" "$2/agent.txt" "$2/log.txt" ;;
esac
