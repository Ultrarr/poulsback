# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Match the complete-mode counters against the 2D and KMS intervals."""

import csv
import json
import runpy
from collections import defaultdict
from pathlib import Path
from statistics import median

P = runpy.run_path(str(Path(__file__).with_name("compare.py")))
game = runpy.run_path(str(Path(__file__).with_name("game_stats.py")))


def read(kind, diag):
    path = P["DATA"] / ("pres" + kind + ("diag" if diag else "ab") + ".jsonl")
    if kind == "games":
        cfg, rows = game["read"](path)
    elif kind == "old":
        cfg, rows = P["read"](path)
    else:
        data = list(map(json.loads, path.read_text().splitlines()))
        cfg = data[0]["config"]
        assert data[0]["event"] == "begin" and cfg["binary"] == "poulscube"
        end = data[-1]
        assert (end["event"], end["mode"], end["debug"], end["xf"]) == (
            "restored",
            "1600x768",
            "0",
            "true",
        )
        rows = [r for r in data if r["event"] == "result"]
        assert [r["case"] for r in rows] == cfg["cases"]
        for r in rows:
            info = r["cube"]
            w, h = r["case"][1:3]
            assert (
                info["window"] == f"{w}x{h}"
                and info["effect"]
                and info["swapinterval"] == 0
            )
            assert abs(info["frames"] / info["seconds"] - info["fps"]) < 0.08
            assert abs(r["ms"] * info["fps"] - 1000) < 0.001
    assert cfg["metrics"] == diag and cfg["debug"] == (80 if diag else 0)
    for r in rows:
        assert r["temp"][1] < 72000 and "SGX535" in r["renderer"]
        assert r["case"][-1] in ("pres", "pres_copy")
        n, c, f, s, sub = r["present"]
        assert n == c + f + s + sub and n % 50 == 0 and n > 0
        if r["case"][-1] == "pres":
            assert f > 0 and (c + sub) <= n * 0.05
        else:
            assert c + sub > 0 and f == 0
        if diag:
            hw = r.get("gpu", r.get("stats"))
            assert hw and not hw["missing"] and not hw["oom_resumes"]
            if r.get("counts"):
                assert not any(
                    r["counts"][k]
                    for k in [
                        "skipped_draws",
                        "skipped_blits",
                        "skipped_clears",
                        "skipped_maps",
                        "programs_refused",
                        "context_stops",
                    ]
                )
    return rows


def key(r):
    a = r["case"]
    return a[3] if a[0] == "window" else a[0], a[1], a[2]


def main():
    forms = ["old", "cube", "games"]
    diagrows = [r for kind in forms for r in read(kind, True)]
    assert len(diagrows) == 24
    with (P["PLOTS"] / "present-diag.csv").open("w", encoding="utf8", newline="") as fp:
        out = csv.writer(fp, lineterminator="\n")
        keys = [
            "jobs_2d",
            "2d_ms",
            "jobs_3d",
            "3d_core_ms",
            "3d_fence_ms",
            "store",
            "vb",
            "missing",
        ]
        out.writerow(
            "app width height path events copy flip skip suboptimal".split() + keys
        )
        for r in diagrows:
            hw = r.get("gpu", r.get("stats"))
            line = [
                *key(r),
                r["case"][-1],
                *r["present"],
                *[hw.get(k, "") for k in keys],
            ]
            out.writerow(line)
            print(*line)
    if not all((P["DATA"] / ("pres" + k + "ab.jsonl")).exists() for k in forms):
        return
    groups = defaultdict(list)
    for kind in forms:
        rows = read(kind, False)
        for a, b in zip(rows[::2], rows[1::2], strict=True):
            assert a["case"][:-1] == b["case"][:-1] and a["case"][-1] != b["case"][-1]
            first = a["case"][-1] == "pres"
            if not first:
                a, b = b, a
            groups[key(a)].append((a, b, first))
    summaries = {}
    with (P["PLOTS"] / "present.csv").open("w", encoding="utf8", newline="") as fp:
        out = csv.writer(fp, lineterminator="\n")
        out.writerow(
            "app width height pairs flip_ms copy_ms flip_fps copy_fps added_ms fps_gain_flip_pct min_pair_delta_ms max_pair_delta_ms faster_flip_pairs flip_events skip_events copy_events copy_skips".split()
        )
        for k, pairs in sorted(groups.items()):
            assert len(pairs) == 4 and sum(pair[2] for pair in pairs) == 2
            x, y, _ = zip(*pairs, strict=True)
            a, b = summaries[k] = [median(r["ms"] for r in series) for series in (x, y)]
            deltas = [r["ms"] - s["ms"] for s, r, _ in pairs]
            stats = [
                a,
                b,
                1000 / a,
                1000 / b,
                b - a,
                100 * (b / a - 1),
                min(deltas),
                max(deltas),
                sum(d > 0 for d in deltas),
            ]
            counts = [
                sum(r["present"][i] for r in series)
                for series, i in [(x, 2), (x, 3), (y, 1), (y, 3)]
            ]
            out.writerow([*k, len(pairs), *(round(v, 5) for v in stats), *counts])
            print(*k, *(round(v, 3) for v in stats))
    apps = ["old", "cube", "q", "oa"]
    curves = [
        (label, col, [summaries[a, w, h][1] - summaries[a, w, h][0] for a in apps])
        for label, col, w, h in [
            ("640×480", P["blue"], 640, 480),
            ("1024×768", P["teal"], 1024, 768),
            ("1600×768", P["gold"], 1600, 768),
        ]
    ]
    axis = 5 * (1 + int(max(max(v) for _, _, v in curves) // 5))
    P["bars"](
        "present",
        "Сколько добавляет принудительное копирование",
        "Разность времени кадра COPY и обычного Present, мс  ·  без композиции",
        ["Треугольник", "poulscube", "QuakeSpasm", "OpenArena"],
        curves,
        axis,
        5,
        "Длительность всей цепочки, включая очереди. Копирование может перекрываться с рендерингом.",
    )


if __name__ == "__main__":
    main()
