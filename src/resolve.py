# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Resolve only Mesa-relative sample bins, using the exact unstripped ELF."""

import argparse
import bisect
import collections
import csv
import hashlib
import json
import os
import subprocess
from pathlib import Path


def symbols(elf):
    rows = []
    it = subprocess.check_output(
        ["nm", "--defined-only", "-nS", str(elf)],
        text=True,
        env=dict(os.environ, LC_ALL="C"),
    )
    for line in it.splitlines():
        f = line.split(maxsplit=3)
        if len(f) == 4 and f[2] in ("t", "T", "w", "W"):
            try:
                rows.append((int(f[0], 16), int(f[1], 16), f[3]))
            except ValueError:
                continue
    return sorted(rows)


def entry(index, syms, ip):
    p = bisect.bisect_right(index, ip) - 1
    if p < 0:
        return "(outside symbols)"
    begin, n, name = syms[p]
    if begin + n <= ip:
        return "(padding or unresolved)"
    return name


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("elf", type=Path)
    p.add_argument("journal", type=Path)
    p.add_argument("csv", type=Path)
    p.add_argument("--expected", required=True, help="sha256 of the tested library")
    p.add_argument("--top", type=int, default=12)
    a = p.parse_args()
    if hashlib.sha256(a.elf.read_bytes()).hexdigest() != a.expected:
        raise ValueError("wrong library")
    syms = symbols(a.elf)
    index = [s[0] for s in syms]
    data = list(map(json.loads, a.journal.read_text().splitlines()))
    assert data[0]["config"]["profile"] and data[-1]["event"] == "restored"
    groups = collections.defaultdict(collections.Counter)
    total = collections.Counter()
    for r in data:
        if r["event"] != "result":
            continue
        assert not r["profile_errors"] and len(r["profile_counts"]) == 1
        n, inside = r["profile_counts"][0]
        assert n >= inside > 0 and sum(r["histogram"].values()) == inside
        game, w, h, opts, build = r["case"]
        key = (game, w, h, opts, build)
        total[key] += n
        for slot, num in r["histogram"].items():
            groups[key][entry(index, syms, int(slot, 16))] += num
    assert len(groups) > 0
    with a.csv.open("w", encoding="utf-8", newline="") as f:
        out = csv.writer(f, lineterminator="\n")
        out.writerow(
            [
                "game",
                "width",
                "height",
                "settings",
                "build",
                "symbol",
                "samples",
                "mesa_total",
                "thread_total",
                "share_of_mesa_pct",
                "share_of_thread_pct",
            ]
        )
        for key, counts in sorted(groups.items()):
            n = counts.total()
            print(key, n, "/", total[key], "Mesa samples")
            for i, (name, num) in enumerate(counts.most_common()):
                mesa, all_pct = 100 * num / n, 100 * num / total[key]
                out.writerow(
                    [*key, name, num, n, total[key], round(mesa, 4), round(all_pct, 4)]
                )
                if i < a.top:
                    print("%6.2f%% %6.2f%%" % (mesa, all_pct), name)


if __name__ == "__main__":
    main()
