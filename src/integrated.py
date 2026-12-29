# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Compare synthetic gains from the combined build, and HUD controls on the mask build."""

import csv
import runpy
from collections import defaultdict
from pathlib import Path
from statistics import median

p = runpy.run_path(str(Path(__file__).with_name("compare.py")))


def demo():
    labs = ["demo1", "demo2", "demo3"]
    series = []
    for name, color, width in [
        ("1024×768", p["blue"], "1024"),
        ("1600×768", p["teal"], "1600"),
    ]:
        vals = []
        for f in ["gamemask", "demo2ab", "demo3ab"]:
            with (p["PLOTS"] / (f + ".csv")).open() as fp:
                (row,) = [
                    s
                    for s in csv.DictReader(fp)
                    if s["game"] == "q" and s["width"] == width
                ]
                assert row["build"] == "mask2" and row["pairs"] == "8"
                vals.append(float(row["gain_pct"]))
        series.append((name, color, vals))
    p["bars"](
        "demos",
        "Маска в трёх сценах QuakeSpasm",
        "Прирост FPS, %  ·  8 пар для каждого разрешения",
        labs,
        series,
        4,
        1,
        "Сравнение со штатной сборкой. Эффект зависит от того, какую часть кадра занимает интерфейс.",
    )


def summary():
    bins = defaultdict(list)
    for f, b in [("allfillab", "fill3"), ("allcutab", "cut")]:
        cfg, rows = p["read"](p["DATA"] / (f + ".jsonl"))
        assert (
            cfg["binary"] == b
            and not cfg["debug"]
            and not cfg["metrics"]
            and len(rows) % 2 == 0
        )
        print(f, len(rows), max(r["temp"][1] for r in rows))
        for a, c in zip(rows[::2], rows[1::2], strict=True):
            assert a["case"][:-1] == c["case"][:-1] and max(a["err"] + c["err"]) <= (
                4 if b == "fill3" else 0
            )
            first = a["case"][-1] == "base"
            if not first:
                a, c = c, a
            assert (a["case"][-1], c["case"][-1]) == ("base", "all1")
            bins[tuple(a["case"][1:5])].append((a["ms"], c["ms"], first))
    assert len(bins) == 12
    with (p["PLOTS"] / "integrated.csv").open("w", newline="") as f:
        out = csv.writer(f, lineterminator="\n")
        out.writerow(
            "width height scene layers pairs base_ms test_ms base_fps test_fps gain_pct pair_min_pct pair_max_pct wins".split()
        )
        for key, rs in sorted(bins.items()):
            a, b, first = zip(*rs)
            assert len(rs) >= 4 and len(rs) == 2 * sum(first)
            x, y = median(a), median(b)
            effects = [100 * (u / v - 1) for u, v in zip(a, b, strict=True)]
            summary = [
                x,
                y,
                1000 / x,
                1000 / y,
                100 * (x / y - 1),
                min(effects),
                max(effects),
                sum(q > 0 for q in effects),
            ]
            out.writerow([*key, len(rs), *[round(v, 5) for v in summary]])
            print(*key, *(round(v, 2) for v in summary))


if __name__ == "__main__":
    demo()
    summary()
