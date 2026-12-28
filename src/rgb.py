# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Paired measurements of the same draw and the unchanged control shader."""

import csv
import runpy
from pathlib import Path
from statistics import mean, median

ROOT = Path(__file__).resolve().parents[1]
read = runpy.run_path(str(ROOT / "src/stats.py"))["read"]


def fit(points):
    x, y = zip(*points, strict=True)
    mx, my = mean(x), mean(y)
    m = sum((a - mx) * (b - my) for a, b in points) / sum((a - mx) ** 2 for a in x)
    c = my - m * mx
    r2 = 1 - sum((b - m * a - c) ** 2 for a, b in points) / sum(
        (b - my) ** 2 for b in y
    )
    return f"ms/frame = {c:.5f} + {m:.5f} ns/px × MPix, R² = {r2:.5f}"


def report(dataset, label, output):
    cfg, rows = read(ROOT / "data" / dataset)
    assert len(rows) == 224 and not any(
        cfg.get(k) for k in ("metrics", "debug", "trace")
    )
    assert all(r["err"] == [0, 0] and r["bits"] == [8, 8, 8, 0] for r in rows)
    pairs = {}
    for i in range(0, len(rows), 2):
        a, b = rows[i : i + 2]
        assert a["case"][:-1] == b["case"][:-1] and {a["case"][-1], b["case"][-1]} == {
            "base",
            label,
        }
        if a["case"][-1] == label:
            a, b = b, a
        target, w, h, s, layers, duration, serial, _ = a["case"]
        assert (target, layers, duration, serial) == ("window", 1, 8300, 0)
        pairs.setdefault((w, h, s), []).append((a["ms"], b["ms"]))
    assert len(pairs) == 14 and all(len(x) == 8 for x in pairs.values())
    with (ROOT / "plots" / output).open("w", encoding="utf-8", newline="") as file:
        out = csv.writer(file, lineterminator="\n")
        out.writerow(
            "width height scene base_ms patch_ms base_fps patch_fps base_mpix_s patch_mpix_s gain_pct min_pair_pct max_pair_pct positive_pairs".split()
        )
        for scene in ("old", "xy4"):
            points = [[], []]
            for (w, h, s), obs in sorted(pairs.items()):
                if s != scene:
                    continue
                before, after = map(median, zip(*obs, strict=True))
                deltas = [100 * (b / p - 1) for b, p in obs]
                fields = [
                    before,
                    after,
                    1000 / before,
                    1000 / after,
                    w * h / 1000 / before,
                    w * h / 1000 / after,
                    100 * (before / after - 1),
                    min(deltas),
                    max(deltas),
                ]
                out.writerow(
                    (
                        w,
                        h,
                        s,
                        *[round(v, 5) for v in fields],
                        sum(d > 0 for d in deltas),
                    )
                )
                print(f"{w}x{h} {s}:", *(f"{x:.3f}" for x in fields))
                for a, b in zip(points, (before, after), strict=True):
                    a.append((w * h / 1e6, b))
            for build, p in zip(("base", label), points, strict=True):
                print(scene, build, fit(p))


if __name__ == "__main__":
    report("rgbsweep.jsonl", "rgb1", "rgb.csv")
    if (ROOT / "data/rgbfinal.jsonl").is_file():
        report("rgbfinal.jsonl", "rgb3", "rgb-final.csv")
