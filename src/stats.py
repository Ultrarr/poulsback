# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Summarize completed performance runs, refusing incomplete or inconsistent samples."""

import argparse
import json
import statistics as st
from collections import defaultdict
from pathlib import Path


def read(filename):
    data = list(map(json.loads, Path(filename).read_text().splitlines()))
    assert data[0]["event"] == "begin"
    s = data[-1]
    assert (
        s["event"] == "restored"
        and s["debug"] == "0"
        and s["xf"] == "true"
        and s["mode"] == "1600x768"
    )
    rows = [r for r in data if r["event"] == "result"]
    cfg = data[0]["config"]
    assert [r["case"] for r in rows] == cfg["cases"]
    assert all(
        0 < r["frames"]
        and abs(1e-6 * (r["t1"] - r["t0"]) / r["frames"] - r["ms"]) < 0.000002
        and 0 < r["temp"][1] < 72000
        and "SGX535" in r["renderer"]
        for r in rows
    )
    return cfg, rows


def summarize(filename):
    cfg, rows = read(filename)
    groups = defaultdict(list)
    for r in rows:
        t, w, h, s, n, interval, serial, *build = r["case"]
        groups[(build[0] if build else "stock", t, w, h, s, n, serial)].append(r)
    print(
        "file",
        filename,
        "trials",
        len(rows),
        "frames",
        sum(r["frames"] for r in rows),
        "peak C",
        max(r["temp"][1] for r in rows) / 1000,
        "debug",
        cfg["debug"],
        "trace",
        cfg.get("trace", False),
        "metrics",
        cfg.get("metrics", False),
    )
    print(
        "build target WxH scene layers serialized N | median_ms FPS MPix/s min_ms max_ms CPU_ms max_err"
    )
    for case, rs in sorted(groups.items()):
        build, t, w, h, s, n, serial = case
        vals = [r["ms"] for r in rs]
        mid = st.median(vals)
        print(
            build,
            t,
            f"{w}x{h}",
            s,
            n,
            serial,
            len(rs),
            "|",
            "%.4f %.2f %.2f %.4f %.4f %.4f %d"
            % (
                mid,
                1000 / mid,
                w * h / 1000 / mid,
                min(vals),
                max(vals),
                st.median(r["cpu_ms"] for r in rs),
                max(max(r["err"]) for r in rs),
            ),
        )


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("paths", nargs="+")
    for path in p.parse_args().paths:
        summarize(path)
