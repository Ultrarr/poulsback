# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Swap sequencing at interval zero with DRI3 Present mode verification."""

import csv
import runpy
from collections import defaultdict
from pathlib import Path
from statistics import median

p = runpy.run_path(str(Path(__file__).with_name("compare.py")))


def read(key):
    cfg, rows = p["read"](p["DATA"] / f"{key}.jsonl")
    assert cfg["binary"] == "order" and cfg["metrics"] == (key == "orderdiag")
    assert cfg["debug"] == (80 if cfg["metrics"] else 0)
    groups = defaultdict(list)
    for r in rows:
        t, w, h, s, n, _, i, b = r["case"]
        assert (t, w, h, n) == ("window", 1024, 768, 16)
        assert max(r["err"]) <= 1
        count, copy, flip, skip, sub = r["present"]
        assert count == copy + flip + skip and sub == 0 and count > 0
        if b == "pres_copy":
            assert not flip and copy
        else:
            assert b == "pres" and not copy and flip
        if cfg["metrics"]:
            assert not r["stats"]["missing"]
            for field in [
                "skipped_draws",
                "skipped_clears",
                "skipped_maps",
                "skipped_blits",
                "programs_refused",
                "context_stops",
            ]:
                assert r["counts"].get(field, 0) == 0
        groups[s, b, i].append(r)
    print(key, len(rows), max(r["temp"][1] for r in rows))
    assert len(groups) == 30 and all(
        len(v) == (1 if cfg["metrics"] else 4) for v in groups.values()
    )
    return groups


def main():
    diag = read("orderdiag")
    groups = read("orderab")
    names = ["swap", "swap-finish", "finish-swap", "flush-swap", "swap-flush"]
    vals = {}
    with (p["PLOTS"] / "order.csv").open("w", newline="") as f:
        out = csv.writer(f, lineterminator="\n")
        out.writerow(
            "scene build sequence n ms min_ms max_ms cpu_ms events copy flip skip suboptimal diag_ms diag_3d_core_ms diag_2d_ms diag_jobs_2d has_counts".split()
        )
        for k, rs in sorted(groups.items()):
            a, b, i = k
            d = diag[k][0]
            vals[k] = median(r["ms"] for r in rs)
            out.writerow(
                [
                    a,
                    b,
                    names[i],
                    len(rs),
                    round(vals[k], 5),
                    min(r["ms"] for r in rs),
                    max(r["ms"] for r in rs),
                    round(median(r["cpu_ms"] for r in rs), 5),
                    *map(sum, zip(*(r["present"] for r in rs))),
                    d["ms"],
                    d["stats"]["3d_core_ms"],
                    d["stats"]["2d_ms"],
                    d["stats"]["jobs_2d"],
                    int(bool(d["counts"])),
                ]
            )
    for s in ["flat", "alpha", "mad"]:
        for b in ["pres", "pres_copy"]:
            print(s, b, *(round(vals[s, b, i], 3) for i in range(5)))


if __name__ == "__main__":
    main()
