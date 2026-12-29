# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Recalculate medians and paired changes from the anonymized run logs."""
import csv
from pathlib import Path
from statistics import median

if not __debug__:
    raise SystemExit("Assertions required")


def read(stem, count):
    with Path(__file__).with_name(stem + ".csv").open(encoding="utf-8") as f:
        rows = list(csv.DictReader(f))
    assert len(rows) == count and all(None not in r for r in rows)
    return rows


def summary(rows, key, old, new, metric):
    values = [[float(r[metric]) for r in rows if r["driver"] == build]
              for build in (old, new)]
    assert len(values[0]) == len(values[1]) > 0
    a, b = map(median, values)
    print(key, metric, round(a, 5), round(b, 5), round(100 * (b / a - 1), 3), "%")
    return a, b


timings = read("timing", 23)
for r in timings:
    assert abs(1e9 * int(r["intervals"]) / int(r["duration_ns"]) - float(r["fps"])) < 1e-6
    assert 0 < float(r["p95_ms"]) <= float(r["p99_ms"]) <= float(r["max_ms"])
for series, games, baseline in [
    (["fixed"], ["QuakeSpasm", "Freedoom", "OpenArena"], "fixed2"),
    (["base1", "base2"], ["OpenArena"], "base"),
]:
    for game in games:
        runs = [r for r in timings if r["game"] == game and r["series"] in series]
        assert len(runs) == 4 * len(series)
        for metric in ("fps", "p95_ms", "p99_ms"):
            summary(runs, game, baseline, "adaptive", metric)
        changes = []
        for i in range(0, len(runs), 2):
            a, b = runs[i:i+2]
            assert a["series"] == b["series"] and a["intervals"] == b["intervals"]
            pair = {r["driver"]: float(r["fps"]) for r in (a, b)}
            changes.append(round(100 * (pair["adaptive"] / pair[baseline] - 1), 3))
        print("paired FPS changes (%)", changes)

for r in read("memory", 9):
    assert int(r["samples"]) > 0 and int(r["refusals"]) == 0
    for group in ("general", "total"):
        seq = [float(r[group + "_" + k]) for k in ("min", "median", "max")]
        assert 0 < seq[0] <= seq[1] <= seq[2]
    assert float(r["general_max"]) <= float(r["total_max"])
quality = read("quality", 10)
assert all(int(r["wrong_frames"]) == 0 for r in quality)
assert sum(int(r["repetitions"]) for r in quality if r["test"].startswith("depth")) == 64
rgb = [r for r in quality if r["test"] == "rgb"]
assert len(rgb) == 2 and all(r["repetitions"] == "360" for r in rgb)
assert all(rgb[0][k] == rgb[1][k] for k in ("draws", "vertices", "colour_loads"))

fp = read("fp32", 76)
times = {}
for name in ("mad0", "mad4", "mad12", "hard0", "hard4", "hard12", "QuakeSpasm", "OpenArena"):
    runs = [r for r in fp if r["workload"] == name]
    if name in ("QuakeSpasm", "OpenArena"):
        assert len(runs) == 8
        for metric in ("fps", "p95_ms"):
            summary(runs, name, "up", "pair", metric)
    else:
        assert len(runs) == 10
        times[name] = summary(runs, name, "up", "pair", "ms_per_frame")
print("mad12 speed ratio", times["mad12"][0] / times["mad12"][1])
for i in (0, 1):
    delta = times["hard12"][i] - times["hard4"][i]
    print("hard GFLOP/s", 32 * 1024 * 768 / (delta * 1e6))
assert {r["scene"]: int(r["different_channels"]) for r in read("precision", 6)
        if int(r["max_step"])} == {"mad12": 95, "mad16": 551}
