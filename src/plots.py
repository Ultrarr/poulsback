# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Rebuild CSV and SVG figures from the original JSON Lines, offline."""

import csv
import runpy
from collections import defaultdict
from html import escape
from pathlib import Path
from statistics import median

ROOT = Path(__file__).resolve().parents[1]
read = runpy.run_path(str(ROOT / "src/stats.py"))["read"]
plots = ROOT / "plots"
data = ROOT / "data"
blue, teal, red, gold = "#235caa", "#007868", "#b63a2a", "#a3650f"


def figure(title, subtitle, labels, datasets, top, step, unit, filename):
    width, height = 960, 494
    left, right, start, end = 75, 895, 135, 415
    svg = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" role="img" aria-labelledby="title desc">',
        f'<title id="title">{escape(title)}</title><desc id="desc">{escape(subtitle)}</desc>',
        '<rect width="100%" height="100%" fill="#f8fbfc"/>',
        '<g fill="#152a39" font-family="DejaVu Sans, sans-serif" font-size="16">',
    ]

    def txt(x, y, value, extra=""):
        svg.append(f'<text x="{x:g}" y="{y:g}" {extra}>{escape(str(value))}</text>')

    def line(x, y, x2, y2, color):
        svg.append(
            f'<path d="M{x:g} {y:g} L{x2:g} {y2:g}" fill="none" stroke="{color}"/>'
        )

    txt(32, 40, title, 'font-size="26" font-weight="700"')
    txt(32, 70, subtitle, 'fill="#475e71"')
    xs = [left + i * (right - left) / (len(labels) - 1) for i in range(len(labels))]

    def y(v):
        assert v <= top, (title, v)
        return end - v / top * (end - start)

    for v in range(0, top + 1, step):
        line(left, y(v), right, y(v), "#ccdae1")
        txt(left - 12, y(v) + 5, v, 'text-anchor="end"')
    for x, label in zip(xs, labels, strict=True):
        txt(x, end + 28, label, 'text-anchor="middle" font-size="15"')
    txt(left, 479, unit, 'font-size="15" fill="#496070"')
    for n, (label, color, values) in enumerate(datasets):
        assert len(labels) == len(values)
        a = 44 + n * (880 / len(datasets))
        line(a, 102, a + 26, 102, color)
        svg.append(f'<circle cx="{a + 13:g}" cy="102" r="5" fill="{color}"/>')
        txt(a + 35, 107, label, f'fill="{color}" font-weight="bold"')
        points = " ".join(
            f"{x:.2f},{y(v):.2f}" for x, v in zip(xs, values, strict=True)
        )
        svg.append(
            f'<polyline fill="none" stroke="{color}" stroke-width="3" points="{points}"/>'
        )
        for x, v in zip(xs, values, strict=True):
            svg.append(
                f'<circle cx="{x:.2f}" cy="{y(v):.2f}" r="5" fill="{color}" stroke="white"><title>{escape(label)} · {v:.2f}</title></circle>'
            )
    svg.append("</g></svg>")
    (plots / (filename + ".svg")).write_text("\n".join(svg) + "\n", encoding="utf-8")


def main():
    plots.mkdir(exist_ok=True)
    groups = defaultdict(list)
    for name in [
        "overdraw",
        "shader1",
        "formats",
        "rgbsweep",
        "rgbfinal",
        "blendab",
        "texgeo",
    ]:
        path = data / (name + ".jsonl")
        if not path.exists() and name in ("rgbsweep", "rgbfinal", "blendab", "texgeo"):
            continue
        cfg, rows = read(path)
        assert not any(cfg.get(k) for k in ("trace", "debug", "metrics"))
        for r in rows:
            t, w, h, s, n, d, serial, *version = r["case"]
            groups[
                name, version[0] if version else "stock", t, w, h, s, n, serial, d
            ].append(r)
    with (plots / "summary.csv").open("w", encoding="utf-8", newline="") as f:
        writer = csv.writer(f, lineterminator="\n")
        writer.writerow(
            "dataset build target width height scene layers serial duration_ms runs ms min_ms max_ms fps mpix_s cpu_ms frames temp_max_C error_max".split()
        )
        for key, rs in sorted(groups.items()):
            ms = [r["ms"] for r in rs]
            mid = median(ms)
            writer.writerow(
                [
                    *key,
                    len(rs),
                    round(mid, 6),
                    min(ms),
                    max(ms),
                    round(1000 / mid, 4),
                    round(key[3] * key[4] / 1000 / mid, 4),
                    round(median(r["cpu_ms"] for r in rs), 5),
                    sum(r["frames"] for r in rs),
                    max(r["temp"][1] for r in rs) / 1000,
                    max(max(r["err"]) for r in rs),
                ]
            )

    def mid(name, s, n=1, w=1024, h=768, build="stock"):
        values = [
            r["ms"]
            for k, rs in groups.items()
            if k[:8] == (name, build, "window", w, h, s, n, 0)
            for r in rs
        ]
        assert len(values) == (8 if name in ("rgbsweep", "rgbfinal") else 4)
        return median(values)

    counts = [1, 2, 4, 8, 16]
    series = [
        (label, color, [mid("overdraw", s, n) for n in counts])
        for label, color, s in [
            ("Без смеси", blue, "flat"),
            ("Z, ближний первым", teal, "front"),
            ("Альфа 0,5", red, "alpha"),
        ]
    ]
    figure(
        "Сколько стоит перекрытие одного пикселя",
        "1024 × 768  ·  мс на кадр, меньше лучше  ·  медиана четырёх запусков",
        counts,
        series,
        80,
        20,
        "Полноэкранных треугольников на кадр. Число слоёв удваивается на каждом шаге.",
        "layers",
    )
    steps = [0, 1, 4, 8, 16]
    series = [
        (label, color, [mid("shader1", s + str(n) if n else "mad0") for n in steps])
        for label, color, s in [
            ("Два канала, фрагменты", red, "mad"),
            ("Один канал, вершины", teal, "scalar"),
        ]
    ]
    figure(
        "Где компилятор выполняет умножение и сложение",
        "1024 × 768  ·  мс на кадр, меньше лучше  ·  общая точка при нуле шагов",
        steps,
        series,
        80,
        20,
        "Число шагов в исходном GLSL. Расстояния по горизонтали условные.",
        "mad",
    )
    if (data / "rgbsweep.jsonl").exists():
        final = (data / "rgbfinal.jsonl").exists()
        modes = [
            (640, 480),
            (800, 384),
            (800, 600),
            (1280, 720),
            (1024, 768),
            (1280, 768),
            (1600, 768),
        ]
        modes.sort(key=lambda m: m[0] * m[1])
        series = [
            (
                label,
                color,
                [
                    w
                    * h
                    / 1000
                    / mid("rgbfinal" if final else "rgbsweep", "old", 1, w, h, b)
                    for w, h in modes
                ],
            )
            for label, color, b in [
                ("Исходная сборка", blue, "base"),
                ("Упаковка RGB до отрисовки", teal, "rgb3" if final else "rgb1"),
            ]
        ]
        figure(
            "Заливка треугольником, vec3 · " + ("rgb3" if final else "rgb1"),
            "Млн пикселей в секунду, больше лучше  ·  медиана восьми запусков",
            [f"{w}×{h}" for w, h in modes],
            series,
            200,
            50,
            "Режим X11, запрос 60 Гц. Показана скорость рендера, а не обновления панели.",
            "fill",
        )


if __name__ == "__main__":
    main()
