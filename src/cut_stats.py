# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Check exact mask coverage and compare adjacent runs of the same scene."""

import csv
import runpy
from collections import defaultdict
from pathlib import Path
from statistics import median

ROOT = Path(__file__).resolve().parents[1]
p = runpy.run_path(str(ROOT / "src/compare.py"))
read, plots, data = p["read"], p["PLOTS"], p["DATA"]


def validate(name, build="mask2"):
    cfg, rows = read(data / (name + ".jsonl"))
    assert cfg["binary"] == "cut" and len(rows) % 2 == 0
    assert all(
        r["err"] == [0, 0]
        and r["bits"] == [8, 8, 8, 8 if r["case"][0] == "rgba8" else 0]
        for r in rows
    )
    print(
        name,
        len(rows),
        "trials",
        sum(r["frames"] for r in rows),
        "frames. Full readback",
        sum(2 * r["case"][1] * r["case"][2] for r in rows),
        "pixels, peak",
        max(r["temp"][1] for r in rows) / 1000,
    )
    pairs = defaultdict(list)
    for i in range(0, len(rows), 2):
        a, b = rows[i : i + 2]
        assert a["case"][:-1] == b["case"][:-1]
        orig = a["case"][7] == "base"
        if not orig:
            a, b = b, a
        assert a["case"][7] == "base" and b["case"][7] == build
        for r in [a, b]:
            if r["counts"]:
                for k in (
                    "skipped_draws",
                    "skipped_clears",
                    "skipped_maps",
                    "skipped_blits",
                    "context_stops",
                    "programs_refused",
                ):
                    assert r["counts"][k] == 0
        pairs[tuple(a["case"][:-1])].append((a, b, orig))
    return cfg, pairs


def main():
    _, exact = validate("cutcheck")
    assert len(exact) == 45
    cfg, diag = validate("cuttrace")
    assert len(diag) == 18 and cfg["debug"] == 80 and cfg["metrics"]
    counts = {}
    for (_, _, _, s, n, _, _), pairs in diag.items():
        assert len(pairs) == 1
        a, b, _ = pairs[0]
        counts[s, n] = [
            r["counts"][k]
            for k in ("mask_pixels", "mask_changes", "draws_gpu")
            for r in [a, b]
        ]
        print(s, n, *(round(v, 2) for v in counts[s, n]))
    cfg, perf = validate("cutab")
    assert len(perf) == 12 and not any(
        cfg.get(k) for k in ("debug", "metrics", "trace")
    )
    times = {}
    with (plots / "cutab.csv").open("w", encoding="utf8", newline="") as f:
        out = csv.writer(f, lineterminator="\n")
        out.writerow(
            "scene repeats pairs base_ms mask_ms base_fps mask_fps gain_pct pair_min_pct pair_max_pct positive_pairs base_cpu_ms mask_cpu_ms base_pixels mask_pixels base_changes mask_changes base_draws mask_draws".split()
        )
        for (_, _, _, s, n, _, _), pairs in sorted(perf.items()):
            assert len(pairs) == 6 and sum(x[2] for x in pairs) == 3
            x, y, _ = zip(*pairs, strict=True)
            a, b = times[s, n] = [median(r["ms"] for r in group) for group in [x, y]]
            cpu = [median(r["cpu_ms"] for r in group) for group in [x, y]]
            pct = [100 * (u["ms"] / v["ms"] - 1) for u, v, _ in pairs]
            values = [
                a,
                b,
                1000 / a,
                1000 / b,
                100 * (a / b - 1),
                min(pct),
                max(pct),
                sum(d > 0 for d in pct),
                *cpu,
            ]
            print(s, n, *(round(v, 3) for v in values))
            out.writerow(
                [
                    s,
                    n,
                    len(pct),
                    *(round(v, 5) for v in values),
                    *counts.get((s, n), [""] * 6),
                ]
            )
    marks = [1, 4, 8, 16]
    series = [
        (name, col, [times["vicon", n][i] for n in marks])
        for i, (name, col) in enumerate(
            [("База", p["blue"]), ("Локальное обновление", p["teal"])]
        )
    ]
    p["bars"](
        "cut",
        "Смена viewport для значков 79 × 73",
        "1024 × 768  ·  мс на кадр, меньше лучше  ·  шесть пар для каждого условия",
        marks,
        series,
        30,
        5,
        "Слева число циклов уменьшения и возврата viewport. Сверяется весь кадр.",
    )


if __name__ == "__main__":
    main()
