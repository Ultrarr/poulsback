# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Compare equal-duration workers with distinct memory access footprints."""

import csv
import runpy
import sys
from collections import defaultdict
from pathlib import Path
from statistics import median

p = runpy.run_path(str(Path(__file__).with_name("compare.py")))


def process(name):
    cfg, rows = p["read"](p["DATA"] / (name + ".jsonl"))
    assert not cfg["metrics"] and not cfg["debug"]
    byscene = defaultdict(lambda: defaultdict(list))
    sizes = sorted(set(r["case"][8] for r in rows))
    count = len(sizes)
    assert len(rows) % count == 0
    for n in range(0, len(rows), count):
        group = rows[n : n + count]
        assert (
            sorted(r["case"][8] for r in group) == sizes
            and len({tuple(r["case"][:8]) for r in group}) == 1
        )
        for r in group:
            t, w, h, scene, _, _, _, build, kb, duty = r["case"]
            assert (t, w, h, build) == ("window", 1024, 768, "base")
            a = r["traffic"]
            t0, c0, b0, i = a["first"]
            t1, c1, b1, j = a["last"]
            assert r["t0"] <= t0 < t1 <= r["t1"] and (t1 - t0) > 0.8 * (
                r["t1"] - r["t0"]
            )
            assert j - i == 8 * (a["records"] - 1) and a["records"] > 20
            assert ((b1 > b0) == (kb > 0)) and round(
                100 * (c1 - c0) / (t1 - t0), 3
            ) == a["cpu_pct"]
            assert round(1000 * (b1 - b0) / (t1 - t0), 3) == a["copy_MB_s"]
            byscene[scene][kb].append(r)
    print(name, len(rows), "trials, peak", max(x["temp"][1] for x in rows) / 1000)
    times = {}
    with (p["PLOTS"] / (name + ".csv")).open("w", encoding="utf8", newline="") as f:
        out = csv.writer(f, lineterminator="\n")
        out.writerow(
            "scene footprint_KiB duty_pct trials ms min_ms max_ms fps client_cpu_ms worker_cpu_pct copy_MB_s pct_ms_vs_idle pct_ms_vs_l1 min_pair_ms_pct_vs_l1 max_pair_ms_pct_vs_l1".split()
        )
        for scene, obs in sorted(byscene.items()):
            for kb, rs in sorted(obs.items()):
                assert len(rs) == len(obs[0])
                a = [r["ms"] for r in rs]
                m = times[scene, kb] = median(a)
                other = median(r["ms"] for r in obs[8])
                paired = [
                    100 * (r["ms"] / s["ms"] - 1)
                    for r, s in zip(rs, obs[8], strict=True)
                ]
                fields = [
                    m,
                    min(a),
                    max(a),
                    1000 / m,
                    median(r["cpu_ms"] for r in rs),
                    *[
                        median(r["traffic"][k] for r in rs)
                        for k in ["cpu_pct", "copy_MB_s"]
                    ],
                    100 * (m / times[scene, 0] - 1),
                    100 * (m / other - 1),
                    min(paired),
                    max(paired),
                ]
                out.writerow([scene, kb, duty, len(rs), *(round(x, 5) for x in fields)])
                if kb == 16384:
                    print(
                        scene,
                        *(round(times[scene, size], 3) for size in sizes),
                        "ms",
                        *(round(x, 2) for x in fields[5:]),
                    )
    if len(byscene) == 10:
        labels = {
            "only": "Очистка",
            "flat": "Однотонный vec4",
            "old": "Однотонный vec3",
            "raw64": "Текстура 64²",
            "raw1024": "Текстура 1024²",
            "small1024": "RGB565 1024²",
            "filt1024": "Билинейная 1024²",
            "idx128": "Индексы 128²",
            "calls32": "1 024 вызова",
            "mad8": "16 FMAD",
        }
        series = [
            (label, color, [100 * (times[s, k] / times[s, 0] - 1) for s in labels])
            for k, color, label in [
                (8, p["blue"], "Копирование в 8 КиБ"),
                (16384, p["teal"], "Копирование в 16 МиБ"),
            ]
        ]
        # Keep negative changes visible by plotting ratios, not log scale.
        series = [
            (label, color, [100 + v for v in values]) for label, color, values in series
        ]
        axis = 20 * (1 + int(max(max(vs) for _, _, vs in series) // 20))
        p["bars"](
            name,
            "Конкуренция за общую память",
            f"Время кадра в % от контроля без копий  ·  {duty}% времени фонового цикла под копирование",
            list(labels.values()),
            series,
            axis,
            20,
            "100% означает неизменное время. Меньше лучше. Одинаковый шаг копирования 4 КиБ.",
            1,
        )


if __name__ == "__main__":
    for name in sys.argv[1:] or ["traffic25"]:
        process(name)
