# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Installed-driver and texture checks. CPU-only bandwidth has separate units."""

import csv
import json
import runpy
from collections import defaultdict
from pathlib import Path
from statistics import median

R = Path(__file__).resolve().parents[1]
D = R / "data"
P = R / "plots"
graph = runpy.run_path(str(R / "src/plots.py"))


def output(file, fields, rows):
    with (P / file).open("w", newline="", encoding="utf-8") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(fields.split())
        w.writerows(
            [[round(v, 5) if isinstance(v, float) else v for v in rec] for rec in rows]
        )


def journal(name, binary, diag=False):
    path = D / (name + ".jsonl")
    if binary == "memrate":
        data = list(map(json.loads, path.read_text().splitlines()))
        cfg = data[0]["config"]
        assert (
            data[-1]["event"] == "restored"
            and data[-1]["xf"] == "true"
            and data[-1]["mode"] == "1600x768"
            and data[-1]["debug"] == "0"
        )
        rows = [r for r in data if r["event"] == "result"]
        assert [r["case"] for r in rows] == cfg["cases"]
    else:
        cfg, rows = graph["read"](path)
    assert cfg["binary"] == binary and bool(cfg["metrics"]) == diag
    print(name, len(rows), "peak", max(r["temp"][1] for r in rows) / 1000)
    for r in rows:
        c = r["case"]
        assert (
            c[:3] == ["window", 1600, 768] and c[7] == "stock" and r["temp"][1] < 72000
        )
        if diag:
            for k in (
                "skipped_draws",
                "skipped_maps",
                "skipped_blits",
                "skipped_clears",
                "context_stops",
                "programs_refused",
            ):
                assert not r["counts"][k]
            if binary != "cut":
                assert r["stats"]["missing"] == r["stats"]["jobs_2d"] == 0
                assert (
                    0.94 < r["stats"]["jobs_3d"] < 1.06
                    and 0.94 < r["counts"]["draws_gpu"] < 1.06
                )
                assert len(r["fragments"]) == 1 and r["fragments"][0].endswith(
                    "1 instructions: a0000000:28a50001"
                )
        if binary != "memrate":
            assert max(r["err"]) <= (1 if c[3][1] == "h" else 0)
        if len(c) == 10:
            flow = r["traffic"]
            t0, c0, b0, i = flow["first"]
            t1, c1, b1, j = flow["last"]
            assert r["t0"] <= t0 < t1 <= r["t1"] and (t1 - t0) > 0.8 * (
                r["t1"] - r["t0"]
            )
            assert (
                j - i == 8 * (flow["records"] - 1)
                and flow["records"] > 20
                and c[9] == 25
            )
            assert (b1 > b0) == bool(c[8]) and round(
                100 * (c1 - c0) / (t1 - t0), 3
            ) == flow["cpu_pct"]
            assert round(1000 * (b1 - b0) / (t1 - t0), 3) == flow["copy_MB_s"]
    return rows


def installation():
    points = []
    for tag in ["before", "after"]:
        obs = journal("installed" + tag, "cut", True)
        assert [r["case"][3] for r in obs] == ["vicon", "gicon", "vrebind", "vicon"]
        for r in obs:
            points.append(
                [tag, r["case"][3], r["ms"], r["counts"]["mask_pixels"], max(r["err"])]
            )
    output("installed.csv", "stage scene ms mask_pixels max_error", points)


def rate():
    by = defaultdict(list)
    for r in journal("memrate", "memrate"):
        c = r["case"]
        kind = c[3]
        n = c[4] if kind != "idle" else c[8]
        assert r["useful_bytes"] == r["passes"] * 1024 * c[4] // (
            2 if kind == "copy" else 1
        )
        assert abs(1000 * r["useful_bytes"] / (r["t1"] - r["t0"]) - r["MB_s"]) < 1e-6
        assert r["ms"] >= c[5]
        by[kind, n].append(r)
    summary = []
    for (op, size), group in sorted(by.items()):
        assert len(group) == 4
        speeds = [
            r["MB_s"] if op != "idle" else r["traffic"]["copy_MB_s"] for r in group
        ]
        cpu = [
            100 * r["cpu_ms"] / r["ms"] if op != "idle" else r["traffic"]["cpu_pct"]
            for r in group
        ]
        summary.append(
            [
                op,
                size,
                len(group),
                median(speeds),
                min(speeds),
                max(speeds),
                median(cpu),
            ]
        )
    output(
        "memrate.csv", "op total_KiB n useful_MB_s min_MB_s max_MB_s cpu_pct", summary
    )


def textures():
    cells = defaultdict(list)
    for name, app in [("walk", "texwalk"), ("reuse", "texreuse")]:
        journal(name + "diag", app, True)
        for source in [name + "ab"] + (["walkmem"] if name == "walk" else []):
            runs = journal(source, app)
            for r in runs:
                c = r["case"]
                cells[name, c[3], c[4], c[8] if len(c) == 10 else 0].append(r)
    summary = []
    contrast = []
    vals = {}
    for key, rs in sorted(cells.items()):
        app, s, n, kb = key
        assert len(rs) == 4
        times = [r["ms"] for r in rs]
        med = median(times)
        vals[key] = med
        summary.append(
            [
                *key,
                len(rs),
                med,
                min(times),
                max(times),
                1000 / med,
                median(r["cpu_ms"] for r in rs),
                max(max(r["err"]) for r in rs),
                median(r.get("traffic", {}).get("cpu_pct", 0) for r in rs),
                median(r.get("traffic", {}).get("copy_MB_s", 0) for r in rs),
            ]
        )
        if kb == 16384:
            controls = cells[app, s, n, 8]
            delta = [
                100 * (x["ms"] / y["ms"] - 1) for x, y in zip(rs, controls, strict=True)
            ]
            assert (
                sum(x["t0"] < y["t0"] for x, y in zip(rs, controls, strict=True)) == 2
            )
            contrast.append(
                [
                    app,
                    s,
                    n,
                    vals[app, s, n, 8],
                    med,
                    100 * (med / vals[app, s, n, 8] - 1),
                    min(delta),
                    max(delta),
                ]
            )
    output(
        "texture-access.csv",
        "test scene size_or_scale worker_KiB n ms min_ms max_ms fps app_cpu_ms max_rgb_error worker_cpu_pct worker_MB_s",
        summary,
    )
    output(
        "texture-load.csv",
        "test scene size_or_scale cached_ms stream_ms increase_pct min_pair_pct max_pair_pct",
        contrast,
    )
    graph["figure"](
        "Размер текстуры при выборке один к одному",
        "1600×768  ·  тот же рисунок, без фонового копирования  ·  мс на кадр",
        ["64²", "256²", "1024²", "2048²"],
        [
            (
                title,
                graph[color],
                [vals["walk", s, n, 0] for n in [64, 256, 1024, 2048]],
            )
            for s, title, color in [
                ("nc8", "RGBA8, nearest", "blue"),
                ("nc4", "565, nearest", "teal"),
                ("nh8", "RGBA8, linear", "red"),
                ("nh4", "565, linear", "gold"),
            ]
        ],
        20,
        4,
        "Четыре повтора. Ось X категориальная. Linear измерен со сдвигом на полтекселя по обеим осям.",
        "texture-size",
    )
    graph["figure"](
        "Повторное использование одного текселя",
        "1600×768  ·  RGBA8, 1024², NEAREST  ·  одинаковые RGB во всех кадрах проверки",
        ["1×1", "2×2", "4×4", "8×8", "16×16"],
        [
            (
                "Время кадра, мс",
                graph["blue"],
                [vals["reuse", "mc8", n, 0] for n in [1, 2, 4, 8, 16]],
            )
        ],
        20,
        4,
        "По горизонтали показан блок пикселей, получающих один тексель. Меньше миллисекунд — лучше.",
        "texture-reuse",
    )


def inventory():
    reader = runpy.run_path(str(R / "src/game_stats.py"))["read"]
    cfg, rows = reader(D / "oabitsdiag.jsonl")
    assert cfg["textures"] and cfg["readback"] and len(rows) == 2
    table = []
    for r in rows:
        game, w, h, v, build = r["case"]
        assert (game, w, h, build) == ("oa", 1600, 768, "installed")
        assert not r["gpu"]["missing"] and r["textures"]
        bits = r["cvars"]["r_texturebits"]
        assert bits == ("0" if v == "auto" else "16")
        sizes = {(8, 8, 8, 8): 4, (8, 8, 8, 0): 4, (4, 4, 4, 4): 2, (5, 5, 5, 0): 2}
        total = 0
        count = 0
        for red, green, blue, alpha, n, texels in r["textures"]:
            total += sizes[red, green, blue, alpha] * texels
            count += n
        m = r["metrics"]
        vals = [m.get("sampled_draws_f" + str(i), 0) / 700 for i in [12, 2, 4]]
        assert (
            abs(
                sum(vals)
                - sum(x for k, x in m.items() if k.startswith("sampled_draws_f")) / 700
            )
            < 0.0001
        )
        table.append(
            [
                bits,
                count,
                total,
                total / 1048576,
                *vals,
                r["process_ms"][0],
                r["gpu"]["3d_core_ms"],
            ]
        )
    output(
        "oa-textures.csv",
        "r_texturebits count estimated_level0_bytes estimated_MiB f12_per_frame f2_per_frame f4_per_frame proc_ms gpu_core_ms",
        table,
    )


if __name__ == "__main__":
    inventory()
    installation()
    rate()
    textures()
