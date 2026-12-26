#!/bin/sh
# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
#
# On the main computer: sh vaio.sh ADDRESS JOB-DIRECTORY [RESULT-DIRECTORY]
# Sends the job to the Vaio, waits for Linux to come back and fetches the result.
set -eu
[ $# -ge 2 ] || { sed -n '5,6p' "$0"; exit 2; }
address=$1 job=$2 result=${3:-result}
[ -f "$job/job.cmd" ] || { echo "no $job/job.cmd"; exit 2; }
vaio() {
	ssh -o ConnectTimeout=5 -o ServerAliveInterval=5 -o ServerAliveCountMax=3 \
		-o StrictHostKeyChecking=no "poulsback@$address" "$@"
}
id=$(tar cf - -C "$job" . | vaio sudo vaio-job run)
echo "job $id sent"
limit=
[ ! -f "$job/timeout" ] || limit=$(tr -cd 0-9 <"$job/timeout")
# the job, the guard's margin, then a crash boot and the starts between them
end=$(($(date +%s) + ${limit:-600} + 1500))
sleep 20
while [ "$(date +%s)" -lt "$end" ]; do
	if [ "$(vaio sudo vaio-job status 2>/dev/null </dev/null)" = "$id idle" ]; then
		mkdir -p "$result"
		vaio sudo vaio-job result </dev/null | tar xf - -C "$result"
		echo "outcome: $(cat "$result/outcome")"
		exit 0
	fi
	sleep 10
done
echo "no answer from the Vaio: it needs a look"
exit 1
