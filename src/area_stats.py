# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Keep clear and scanout fixed while varying shaded width or synchronization."""

import csv
import runpy
from collections import defaultdict
from pathlib import Path
from statistics import median

p = runpy.run_path(str(Path(__file__).with_name("plots.py")))


def group(key):
    cfg, rows = p["read"](p["data"] / f"{key}.jsonl")
    bins = defaultdict(list)
    diag = key.endswith("diag")
    assert cfg["debug"] == (80 if diag else 0)
    assert cfg["binary"] == "area"
    for r in rows:
        target, w, h, s, n, _, f, b = r["case"]
        assert (target, w, h, b) == ("window", 1024, 768, "base")
        assert max(r["err"]) <= 2 and (r["z"] == 24) == s.startswith("z")
        assert r["bits"][:3] == [8] * 3
        if diag:
            for k in (
                "skipped_draws",
                "skipped_clears",
                "skipped_blits",
                "skipped_maps",
                "programs_refused",
                "context_stops",
            ):
                assert not r["counts"][k]
            assert r["stats"]["missing"] == 0
        bins[s, n, f].append(r)
    assert len(bins) == 53 and all(len(v) == (1 if diag else 4) for v in bins.values())
    print(
        key,
        len(rows),
        sum(r["frames"] for r in rows),
        max(r["temp"][1] for r in rows),
        max(max(r["err"]) for r in rows),
    )
    return bins


def main():
    diag = group("areadiag")
    bins = group("areaab")
    assert diag.keys() == bins.keys()
    vals = {}
    with (p["plots"] / "area.csv").open("w", newline="") as f:
        out = csv.writer(f, lineterminator="\n")
        counters = [
            "jobs_3d",
            "jobs_2d",
            "ta_ms",
            "3d_ms",
            "3d_core_ms",
            "3d_fence_ms",
            "store",
            "vb",
        ]
        out.writerow(
            [
                "scene",
                "width_16ths",
                "finish_every",
                "n",
                "ms",
                "min_ms",
                "max_ms",
                "cpu_ms",
                "max_rgb_error",
                "diag_ms",
                *["diag_" + k for k in counters],
            ]
        )
        for k, rs in sorted(bins.items()):
            d = diag[k][0]
            vs = [r["ms"] for r in rs]
            vals[k] = median(vs)
            out.writerow(
                [
                    *k,
                    len(vs),
                    round(vals[k], 5),
                    min(vs),
                    max(vs),
                    round(median(r["cpu_ms"] for r in rs), 5),
                    max(max(r["err"]) for r in rs),
                    d["ms"],
                    *[d["stats"][z] for z in counters],
                ]
            )
    for s in sorted({k[0] for k in vals}):
        print(
            s,
            *(round(vals[s, x, 0], 3) for x in (1, 4, 8, 12, 16)),
            "finish",
            *[round(vals[s, 16, n], 3) for n in (1, 2, 4, 8) if (s, 16, n) in vals],
        )
    print("clear", vals["flat", 0, 0])
    for tag, series, top, step in [
        (
            "area",
            [
                ("flat", "vec4"),
                ("old", "vec3"),
                ("raw", "RGBA8 NPOT"),
                ("alpha", "Смешивание"),
            ],
            12,
            2,
        ),
        ("depth", [("zpass", "Z прошёл"), ("zreject", "Z не прошёл")], 50, 10),
    ]:
        lines = [
            (name, p[c], [vals[s, x, 0] for x in (4, 8, 12, 16)])
            for (s, name), c in zip(series, ["blue", "teal", "gold", "red"])
        ]
        p["figure"](
            "Цена увеличения площади закраски"
            if tag == "area"
            else "Отсечение по глубине с тяжёлым шейдером",
            "Экран и очистка 1024×768 фиксированы  ·  мс за кадр  ·  четыре повтора",
            ["25%", "50%", "75%", "100%"],
            lines,
            top,
            step,
            "По горизонтали доля площади, покрытая геометрией. Нулевая точка без геометрии не включена.",
            tag,
        )


if __name__ == "__main__":
    main()
