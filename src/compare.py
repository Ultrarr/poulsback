# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Generate horizontal, labelled paired bars. Data from local results only."""

import csv
import runpy
from collections import defaultdict
from html import escape
from pathlib import Path
from statistics import median

ROOT = Path(__file__).resolve().parents[1]
read = runpy.run_path(str(ROOT / "src/stats.py"))["read"]
PLOTS = ROOT / "plots"
DATA = ROOT / "data"
blue, teal, gold, red = "#235caa", "#007868", "#a3650f", "#b63a2a"


def bars(filename, title, note, labels, series, axis, step, foot, precision=2):
    width = 960
    left, right = 240, 850
    h = len(series) * 22 + 24
    end = 160 + len(labels) * h
    svg = [
        f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {end + 62}" role="img" aria-labelledby="title desc">',
        f'<title id="title">{escape(title)}</title><desc id="desc">{escape(note)}</desc>',
        '<rect width="100%" height="100%" fill="#f8fbfc"/>',
        '<g fill="#152a39" font-family="DejaVu Sans, sans-serif" font-size="16">',
    ]

    def txt(x, y, s, extra=""):
        svg.append(f'<text x="{x:g}" y="{y:g}" {extra}>{escape(str(s))}</text>')

    txt(30, 40, title, 'font-size="25" font-weight="bold"')
    txt(30, 70, note, 'fill="#475e71"')
    for n, (label, color, vs) in enumerate(series):
        assert len(vs) == len(labels)
        x = 30 + 880 * n / len(series)
        svg.append(f'<rect x="{x:g}" y="93" width="15" height="15" fill="{color}"/>')
        txt(x + 24, 106, label, f'fill="{color}" font-weight="bold"')

    def size(v):
        return v * (right - left) / axis

    for t in range(0, axis + 1, step):
        x = left + size(t)
        svg.append(f'<path d="M{x:g} 149 V{end}" stroke="#c9d8e1"/>')
        txt(x, 140, t, 'text-anchor="middle" fill="#526c79"')
    for i, label in enumerate(labels):
        y = 160 + i * h
        txt(left - 15, y + (h - 24) / 2 + 2, label, 'text-anchor="end"')
        for n, (name, color, vs) in enumerate(series):
            v = vs[i]
            assert 0 <= v <= axis
            yy = y + 22 * n
            svg.append(
                f'<rect x="{left}" y="{yy}" width="{size(v):.2f}" height="16" rx="2" fill="{color}"/>'
            )
            txt(
                left + size(v) + 9,
                yy + 14,
                f"{v:.{precision}f}".replace(".", ","),
                f'fill="{color}" font-weight="bold"',
            )
    txt(30, end + 36, foot, 'fill="#475e71" font-size="15"')
    svg.append("</g></svg>")
    (PLOTS / (filename + ".svg")).write_text("\n".join(svg) + "\n", encoding="utf8")


def texgeo():
    cfg, rows = read(DATA / "texgeo.jsonl")
    assert not any(cfg.get(k) for k in ("trace", "metrics", "debug"))
    c, trace = read(DATA / "diag4.jsonl")
    assert c["metrics"] and c["debug"] == 80 and c["trace"]
    groups = defaultdict(list)
    for r in rows:
        groups[r["case"][3]].append(r)
    assert len(trace) == len(groups) == 32
    times = {}
    with (PLOTS / "texgeo.csv").open("w", newline="", encoding="utf8") as f:
        out = csv.writer(f, lineterminator="\n")
        out.writerow(
            "scene n ms min_ms max_ms fps cpu_ms max_error_rgb diag_fs_length diag_gpu_draws diag_joins diag_ta_ms diag_raster_ms diag_core_ms".split()
        )
        for r in trace:
            s = r["case"][3]
            trials = groups[s]
            assert len(trials) == 6
            for x in trials:
                assert x["case"][:5] == r["case"][:5] and x["case"][6:] == r["case"][6:]
            t = [x["ms"] for x in trials]
            m = times[s] = median(t)
            cpu = median(x["cpu_ms"] for x in trials)
            counts = r["counts"]
            for k in (
                "skipped_draws",
                "skipped_blits",
                "skipped_clears",
                "programs_refused",
                "context_stops",
            ):
                assert counts[k] == 0
            assert len(r["fragments"]) == 1
            alen = len(r["fragments"][0].split("instructions: ")[1].split())
            fields = [
                len(t),
                m,
                min(t),
                max(t),
                1000 / m,
                cpu,
                max(max(x["err"]) for x in trials),
                alen,
                counts["draws_gpu"],
                counts["open_joins"],
                *[r["stats"][k] for k in ["ta_ms", "3d_ms", "3d_core_ms"]],
            ]
            out.writerow([s, *(round(v, 5) for v in fields)])
            print(s, *(round(v, 2) for v in fields[1:8]))
    series = [
        (name, col, [times[p + str(i)] for i in [64, 256, 1024]])
        for name, col, p in [
            ("Ближайший тексель", blue, "raw"),
            ("Билинейная", teal, "filt"),
        ]
    ]
    bars(
        "texture",
        "Одна выборка RGBA8 и одна MOV",
        "1024 × 768  ·  мс на кадр, меньше лучше  ·  без мип-уровней",
        ["64 × 64", "256 × 256", "1024 × 1024"],
        series,
        16,
        4,
        "Размер текстуры указан слева. Каждая полоса показывает медиану шести запусков.",
    )
    series = [
        (name, col, [times[p + str(i)] for i in [8, 32, 64, 128]])
        for name, col, p in [
            ("Клиентский массив", blue, "grid"),
            ("VBO", teal, "vbo"),
            ("VBO с индексами", gold, "idx"),
        ]
    ]
    bars(
        "geometry",
        "Одинаковая заливка разной сеткой",
        "1024 × 768  ·  мс на кадр, меньше лучше  ·  один вызов OpenGL",
        ["128 треугольников", "2 048", "8 192", "32 768"],
        series,
        24,
        4,
        "Две грани на ячейку. Для индексного варианта каждый узел хранится один раз.",
    )


if __name__ == "__main__":
    texgeo()
