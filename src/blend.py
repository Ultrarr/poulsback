# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Compare identical draws in adjacent trials using both run orders."""

import csv
import runpy
from collections import defaultdict
from pathlib import Path
from statistics import median

ROOT = Path(__file__).resolve().parents[1]
read = runpy.run_path(str(ROOT / "src/stats.py"))["read"]
graph = runpy.run_path(str(ROOT / "src/plots.py"))


def main():
    cfg, rows = read(ROOT / "data/blendab.jsonl")
    assert (
        not any(cfg.get(k) for k in ("debug", "trace", "metrics")) and len(rows) == 144
    )
    groups = defaultdict(list)
    for i in range(0, len(rows), 2):
        a, b = rows[i : i + 2]
        assert a["case"][:-1] == b["case"][:-1] and {a["case"][-1], b["case"][-1]} == {
            "base",
            "blend1",
        }
        basefirst = a["case"][-1] == "base"
        if not basefirst:
            a, b = b, a
        target, w, h, s, n, ms, serial, _ = a["case"]
        assert (target, w, h, ms, serial) == ("window", 1024, 768, 5900, 0)
        groups[s, n].append((a["ms"], b["ms"], basefirst))
    points = {}
    with (ROOT / "plots/blend.csv").open("w", encoding="utf-8", newline="") as f:
        out = csv.writer(f, lineterminator="\n")
        out.writerow(
            "scene layers base_ms patch_ms base_fps patch_fps gain_pct min_pair_gain_pct max_pair_gain_pct positive_pairs".split()
        )
        for (s, n), obs in sorted(groups.items()):
            b, p, order = zip(*obs, strict=True)
            assert len(b) == 8 and sum(order) == 4
            a, c = median(b), median(p)
            changes = [100 * (x / y - 1) for x, y, _ in obs]
            values = [
                a,
                c,
                1000 / a,
                1000 / c,
                100 * (a / c - 1),
                min(changes),
                max(changes),
            ]
            out.writerow(
                [s, n, *[round(x, 5) for x in values], sum(x > 0 for x in changes)]
            )
            print(s, n, *(f"{x:.3f}" for x in values))
            if s == "alpha":
                points[n] = (a, c)
    counts = sorted(points)
    series = [
        ("Исходная сборка", graph["blue"], [points[n][0] for n in counts]),
        ("SOP2 с прямым чтением", graph["teal"], [points[n][1] for n in counts]),
    ]
    graph["figure"](
        "Смешивание однотонных слоёв, альфа 0,5",
        "1024 × 768  ·  мс на кадр, меньше лучше  ·  медиана восьми запусков",
        counts,
        series,
        80,
        20,
        "Число слоёв. Каждый следующий замер удваивает количество треугольников.",
        "blend",
    )


if __name__ == "__main__":
    main()
