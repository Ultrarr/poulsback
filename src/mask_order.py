# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Sensitivity to launch order in the isolated viewport-mask trials."""

import csv
import runpy
from collections import defaultdict
from html import escape
from pathlib import Path
from statistics import median

R = Path(__file__).resolve().parents[1]
read = runpy.run_path(str(R / "src/game_stats.py"))["read"]


def main():
    table = defaultdict(list)
    for label in ["gamemask", "demo2ab", "demo3ab", "offab"]:
        cfg, rows = read(R / "data" / (label + ".jsonl"))
        assert not cfg.get("debug") and not cfg.get("readback")
        for a, b in zip(rows[::2], rows[1::2], strict=True):
            assert a["case"][:-1] == b["case"][:-1]
            first = a["case"][-1] == "mask2"
            if first:
                a, b = b, a
            g, w, h, v, base = a["case"]
            assert base == "base" and b["case"][-1] == "mask2"
            name = cfg.get("quake_demo", "demo1") if g == "q" else "OpenArena"
            table[name, w, h, v].append((first, 100 * (a["ms"] / b["ms"] - 1)))
    with (R / "plots/order-mask.csv").open("w", newline="") as f:
        wr = csv.writer(f, lineterminator="\n")
        wr.writerow(
            "scene width height variant mask_first_median_pct base_first_median_pct pair_median_pct wins n".split()
        )
        for k, rs in table.items():
            assert len(rs) == 8 and sum(i for i, x in rs) == 4
            stats = [median(x for i, x in rs if i == first) for first in (True, False)]
            a = [x for i, x in rs]
            wr.writerow(
                [
                    *k,
                    *(round(v, 5) for v in stats + [median(a)]),
                    sum(x > 0 for x in a),
                    len(rs),
                ]
            )
            print(*k, *(round(s, 2) for s in stats))
    plot(table)


def plot(table):
    svg = [
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 980 720" role="img" aria-labelledby="title desc">',
        '<title id="title">Разброс эффекта локальной маски по парам</title>',
        '<desc id="desc">Зависимость изменения FPS от порядка запуска вариантов. 1024 и 1600 пикселей по ширине.</desc>',
        '<rect width="980" height="720" fill="#f8fbfc"/>',
        '<g font-family="DejaVu Sans, sans-serif" font-size="16" fill="#152a39">',
    ]

    def text(x, y, s, style=""):
        svg.append(f'<text x="{x}" y="{y}" {style}>{escape(s)}</text>')

    def px(pct):
        return 416 + 80 * pct

    def dot(x, y, first):
        if first:
            svg.append(
                f'<circle cx="{x:.2f}" cy="{y}" r="4.4" fill="#14629c" fill-opacity="0.78" stroke="#fff" stroke-width="0.7"/>'
            )
        else:
            svg.append(
                f'<rect x="{x - 4:.2f}" y="{y - 4}" width="8" height="8" fill="#ae5606" fill-opacity="0.78" stroke="#fff" stroke-width="0.7"/>'
            )

    text(
        30,
        41,
        "Как порядок запуска влияет на оценку маски",
        'font-weight="bold" font-size="25"',
    )
    text(30, 74, "Изменение FPS в каждой из восьми пар, %  ·  правее нуля патч быстрее")
    dot(36, 105, True)
    text(53, 111, "Сначала патч")
    dot(259, 105, False)
    text(275, 111, "Сначала база")
    text(912, 111, "Медиана пар", 'text-anchor="middle" font-size="14"')
    for tick in range(-2, 7):
        x = px(tick)
        color = "#7d8d9a" if tick == 0 else "#d5dfe5"
        svg.append(f'<path d="M{x} 152V637" stroke="{color}"/>')
        text(x, 142, str(tick), 'text-anchor="middle"')
    keys = [
        (n, w, 768, "default")
        for n in ("demo1", "demo2", "demo3", "OpenArena")
        for w in (1024, 1600)
    ] + [(n, 1024, 768, "nohud") for n in ("demo1", "OpenArena")]
    for j, key in enumerate(keys):
        y = 176 + 48 * j
        n, w, _, v = key
        if j in [2, 4, 6, 8]:
            svg.append(f'<path d="M28 {y - 24}H950" stroke="#d5dfe5"/>')
        text(30, y + 5, n + (" без панели" if v == "nohud" else ""), 'font-size="14"')
        text(240, y + 5, str(w), 'text-anchor="end" font-size="14"')
        seen = [0, 0]
        for first, gain in table[key]:
            assert -2 < gain < 6
            dot(px(gain), y + (-11 if first else 3) + 5 * seen[first], first)
            seen[first] += 1
        text(
            946,
            y + 5,
            f"{median(x for i, x in table[key]):+.2f}%".replace(".", ","),
            'text-anchor="end" font-weight="bold"',
        )
    text(
        30,
        671,
        "Ширина 1024 или 1600, высота 768. В двух нижних строках панель отключена на обеих сборках.",
        'font-size="15"',
    )
    text(
        30,
        696,
        "Для каждой пары взято отношение FPS патча к FPS базы. В таблицах отчёта сравниваются медианы времени.",
        'font-size="15"',
    )
    svg.append("</g></svg>")
    (R / "plots/order-mask.svg").write_text("\n".join(svg) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
