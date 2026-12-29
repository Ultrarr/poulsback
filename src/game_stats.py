# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Summarize pairs of matched game segments and shader histograms offline."""

import argparse
import ast
import csv
import json
import math
import runpy
from collections import defaultdict
from pathlib import Path
from statistics import median

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "plots"


def quantile(arr, q):
    return sorted(arr)[math.ceil(len(arr) * q) - 1]


def options():
    # Inspect literal settings without running the X11 program.
    tree = ast.parse((ROOT / "src/games.py").read_text())
    return {
        s.targets[0].id: ast.literal_eval(s.value)
        for s in tree.body
        if isinstance(s, ast.Assign)
        and isinstance(s.targets[0], ast.Name)
        and s.targets[0].id in ("QBASE", "OBASE", "QOPTIONS", "OOPTIONS")
    }


def read(path):
    config = options()
    rows = list(map(json.loads, path.read_text().splitlines()))
    assert rows[0]["event"] == "begin"
    cfg = rows[0]["config"]
    assert cfg["swaps"] and cfg["stop"] == 900
    last = rows[-1]
    assert (
        last["event"] == "restored"
        and last["mode"] == "1600x768"
        and last["debug"] == "0"
        and last["xf"] == "true"
    )
    trials = [r for r in rows if r["event"] == "result"]
    assert [r["case"] for r in trials] == cfg["cases"]
    for r in trials:
        g, w, h, v, b = r["case"]
        assert (
            r["loaded"]
            and r["renderer"] == "SGX535"
            and r["mode"] == f"{w}x{h}"
            and 0 < r["temp"][1] < 72000
        )
        assert any("PB_BEGIN" in s for s in r["info"])
        if g == "q":
            demo = cfg.get("quake_demo", "demo1")
            assert demo in ("demo1", "demo2", "demo3")
            assert any(f"Playing demo from {demo}.dem" in s for s in r["info"])
            assert r["frames"] >= 900 and (demo != "demo1" or r["frames"] == 969)
            assert len({q["frames"] for q in trials if q["case"][0] == "q"}) == 1
        else:
            assert any("Demo file:" in s for s in r["info"]) and any(
                "PB_PROFILE" in s for s in r["info"]
            )
            assert r["swap_interval"] == [200, 900] and r["frames"] == 700
        if cfg.get("cvars") and not cfg.get("probe_cvars"):
            kind = "Q" if g == "q" else "O"
            expected = config[kind + "BASE"] | config[kind + "OPTIONS"][v]
            assert r["cvars"] == expected, (
                r["case"],
                {
                    k: (val, r["cvars"].get(k))
                    for k, val in expected.items()
                    if r["cvars"].get(k) != val
                },
            )
        if cfg.get("metrics"):
            assert (
                r["window"][:2] == [200, 900]
                and r["skips"]
                and not any(r["skips"].values())
            )
        r["gaps"] = [x / 1000 for x in r["gaps_us"][199:899]]
        r["ms"] = r["window_ns"] / 700e6
        assert len(r["gaps"]) == 700 and abs(sum(r["gaps"]) / 700 - r["ms"]) < 0.00051
        r["swap"] = sum(r["swap_us"][199:899]) / 700000
    return cfg, trials


def hist(rows, path):
    with path.open("w", newline="", encoding="utf8") as fp:
        out = csv.writer(fp, lineterminator="\n")
        out.writerow(
            "game width height settings build draws vertex_refs draw_pct vertex_pct words textures phase first_bank second_bank major_opcodes".split()
        )
        for r in rows:
            shapes = sorted(r["shapes"], reverse=True)
            d, n = [r["metrics"][s] for s in ["draws_gpu", "vertices_gpu"]]
            assert sum(s[0] for s in shapes) == d and sum(s[1] for s in shapes) == n
            print(
                *r["case"],
                len(shapes),
                "shapes,",
                round(d / 700, 1),
                "draws/frame,",
                round(n / 700, 1),
                "refs/frame",
            )
            for i, s in enumerate(shapes):
                first = [*s[:2], round(100 * s[0] / d, 4), round(100 * s[1] / n, 4)]
                assert len(s[7:]) == min(48, s[2])
                fields = first + s[2:7] + [" ".join(map(str, s[7:]))]
                out.writerow([*r["case"], *fields])
                if i < 6:
                    print(" ", *fields)


def metrics(rows, path):
    keys = [
        "draws_gpu",
        "vertices_gpu",
        "open_joins",
        "mask_pixels",
        "mask_changes",
        "upload_bytes",
        "shadow_copy_bytes",
        "target_copy_bytes",
        "colour_loads_sampled",
        "sampled_draws_f12",
    ]
    hw = [
        "jobs_3d",
        "jobs_2d",
        "ta_ms",
        "3d_ms",
        "3d_core_ms",
        "3d_fence_ms",
        "store",
        "vb",
        "missing",
    ]
    with path.open("w", newline="", encoding="utf8") as fp:
        out = csv.writer(fp, lineterminator="\n")
        out.writerow(
            "game width height settings build frame_ms client_cpu_ms x_cpu_ms draw_elapsed_ms".split()
            + keys
            + hw
        )
        for r in rows:
            m = r["metrics"]
            values = (
                [
                    r["window"][2],
                    *r["process_ms"],
                    m.get("cpu_ns_vertex_gpu", 0) / 700e6,
                ]
                + [m.get(k, 0) / 700 for k in keys]
                + [r["gpu"].get(k, "") for k in hw]
            )
            out.writerow(
                [
                    *r["case"],
                    *(round(v, 5) if isinstance(v, float) else v for v in values),
                ]
            )


def paired(rows, path):
    assert len(rows) % 2 == 0
    groups = defaultdict(list)
    for i in range(0, len(rows), 2):
        a, b = rows[i : i + 2]
        assert a["case"][:3] == b["case"][:3]

        # Some series vary only the driver while holding a nondefault HUD setting fixed.
        if a["case"][3] != b["case"][3]:
            if path.stem == "oabitsab":
                assert a["case"][4] == b["case"][4] == "installed" and {
                    a["case"][3],
                    b["case"][3],
                } == {"auto", "tex16"}
            elif path.stem == "nativeplay":
                assert (a["case"][1], a["case"][2]) == (1600, 768)
                alt = "bilinear" if a["case"][0] == "q" else "fastsky"
                assert {tuple(r["case"][3:]) for r in [a, b]} == {
                    ("default", "base"),
                    (alt, "mask2"),
                }
            else:
                assert a["case"][4] == b["case"][4] == "base"
            index, value = 3, "auto" if path.stem == "oabitsab" else "default"
        else:
            variants = frozenset([a["case"][4], b["case"][4]])
            assert len(variants) == 2
            index = 4
            if "base" in variants:
                value = "base"
            elif variants == {"mask2", "all1"}:
                value = "mask2"
            else:
                assert variants == {"pres", "pres_copy"}
                value = "pres"

        def ref(r):
            return r["case"][index] == value

        assert ref(a) != ref(b)
        first = ref(a)
        if not first:
            a, b = b, a
        groups[tuple(b["case"])].append((a, b, first))
    with path.open("w", newline="", encoding="utf8") as fp:
        out = csv.writer(fp, lineterminator="\n")
        out.writerow(
            "game width height settings build pairs base_ms test_ms base_fps test_fps gain_pct pair_min_pct pair_max_pct positive_pairs base_p50_ms test_p50_ms base_p95_ms test_p95_ms base_p99_ms test_p99_ms base_swap_ms test_swap_ms".split()
        )
        for key, pairs in sorted(groups.items()):
            assert len(pairs) >= 2 and sum(p[2] for p in pairs) * 2 == len(pairs)
            a, b, _ = zip(*pairs, strict=True)
            am, bm = [median(r["ms"] for r in group) for group in [a, b]]
            pct = [100 * (x["ms"] / y["ms"] - 1) for x, y, _ in pairs]
            summary = [
                am,
                bm,
                1000 / am,
                1000 / bm,
                100 * (am / bm - 1),
                min(pct),
                max(pct),
                sum(p > 0 for p in pct),
            ]
            tails = [
                median(quantile(r["gaps"], q) for r in group)
                for q in [0.5, 0.95, 0.99]
                for group in [a, b]
            ]
            waits = [median(r["swap"] for r in group) for group in [a, b]]
            out.writerow(
                [*key, len(pct), *(round(s, 5) for s in summary + tails + waits)]
            )
            print(*key, len(pct), *(round(s, 2) for s in summary))


def speed_graph(path):
    draw = runpy.run_path(str(ROOT / "src/compare.py"))
    with path.open(encoding="utf8") as f:
        rows = list(csv.DictReader(f))
    labels = [
        ("Quake" if r["game"] == "q" else "OpenArena")
        + " "
        + r["width"]
        + "×"
        + r["height"]
        for r in rows
    ]
    scale = [float(r["gain_pct"]) for r in rows]
    draw["bars"](
        "mask-fps",
        "Ускорение игр после изменения маски",
        "Прирост FPS, %  ·  одинаковый отрезок 700 кадров  ·  восемь пар на режим",
        labels,
        [("Патч относительно базы", draw["teal"], scale)],
        5,
        1,
        "Частное медиан времени кадра. Обе сборки запускаются первыми одинаково часто.",
    )


def mask_graph(rows):
    draw = runpy.run_path(str(ROOT / "src/compare.py"))
    labels = []
    left = []
    right = []
    for a, b in zip(rows[::2], rows[1::2], strict=True):
        g, w, h, _, s = a["case"]
        assert s == "base" and a["case"][:-1] == b["case"][:-1]
        labels.append(f"{'Quake' if g == 'q' else 'OpenArena'} {w}×{h}")
        left.append(a["metrics"]["mask_pixels"] / 700e6)
        right.append(b["metrics"]["mask_pixels"] / 700e6)
    draw["bars"](
        "mask-area",
        "Сколько пикселей затрагивает смена маски",
        "Млн пикселей на кадр, меньше лучше  ·  700 кадров  ·  счётчики Mesa",
        labels,
        [("База", draw["blue"], left), ("Локальное обновление", draw["teal"], right)],
        10,
        2,
        "Суммируются площади прямоугольников ISP. Один пиксель может попасть в счётчик несколько раз.",
    )


def coverage(rows, path):
    with path.open("w", newline="", encoding="utf8") as fp:
        out = csv.writer(fp, lineterminator="\n")
        out.writerow(
            "game width height build count fb_w fb_h changes objects pixels old_x0 old_y0 old_x1 old_y1 new_x0 new_y0 new_x1 new_y1".split()
        )
        for r in rows:
            g, w, h, _, b = r["case"]
            for n, k in [("mask_pixels", 5), ("mask_changes", 3), ("mask_objects", 4)]:
                assert sum(x[0] * x[k] for x in r["rects"]) == r["metrics"][n]
            for rect in r["rects"]:
                out.writerow([g, w, h, b, *rect])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("journals", nargs="+", type=Path)
    for path in parser.parse_args().journals:
        cfg, rows = read(path)
        assert not cfg.get("profile")
        print(
            path.name, len(rows), "trials, peak", max(r["temp"][1] for r in rows) / 1000
        )
        if path.stem == "maskdiag":
            mask_graph(rows)
        if cfg.get("rects"):
            coverage(rows, OUT / (path.stem + "-boxes.csv"))
        if cfg.get("shaders"):
            hist(rows, OUT / (path.stem + "-shapes.csv"))
        if cfg.get("metrics"):
            metrics(rows, OUT / (path.stem + "-metrics.csv"))
        elif not any(cfg.get(s) for s in ("debug", "readback", "shaders")):
            paired(rows, OUT / (path.stem + ".csv"))

        if path.stem == "gamemask":
            speed_graph(OUT / "gamemask.csv")


if __name__ == "__main__":
    main()
