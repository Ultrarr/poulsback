# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Compare framebuffer coverage and characterise game readback variability."""

import csv
import runpy
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
p = runpy.run_path(str(ROOT / "src/compare.py"))
g = runpy.run_path(str(ROOT / "src/game_stats.py"))
d = ROOT / "data"


def masks():
    cfg, pairs = runpy.run_path(str(ROOT / "src/cut_stats.py"))["validate"](
        "cutall", "all1"
    )
    assert cfg["metrics"] and len(pairs) == 45
    # pixels.py also checks grid occupancy before comparing representatives.
    import json

    raw = [
        r
        for r in map(json.loads, (d / "pixels5.jsonl").read_text().splitlines())
        if r["event"] == "result"
    ]
    assert len(raw) == 18
    for a, b in zip(raw[::2], raw[1::2], strict=True):
        assert (
            a["case"][:-1] == b["case"][:-1]
            and a["case"][-1] == "base"
            and b["case"][-1] == "all1"
        )
        assert a["uniformity"] == b["uniformity"] == 0 and a["samples"] == b["samples"]
    out = []
    for label, stride in [("reachpilot", 2), ("reachab", 3)]:
        cfg, rows = p["read"](d / (label + ".jsonl"))
        assert cfg["binary"] == "reach" and cfg["metrics"]
        print(
            label,
            "runs",
            len(rows),
            "frames",
            sum(r["frames"] for r in rows),
            "pixels",
            sum(r["frames"] * r["case"][1] * r["case"][2] for r in rows),
            "max",
            max(r["temp"][1] for r in rows),
        )
        for i in range(0, len(rows), stride):
            variants = rows[i : i + stride]
            assert [r["case"][-1] for r in variants] == ["base", "mask2", "all1"][
                :stride
            ]
            a = variants[0]
            for r in variants:
                assert r["case"][:-1] == a["case"][:-1]
                assert (
                    r["frames"] == len(r["coverage"]) == 48 and r["stencil_bits"] == 8
                )
                assert r["coverage"] == a["coverage"], r["case"]
                if r["counts"]:
                    for k in [
                        "skipped_draws",
                        "skipped_clears",
                        "skipped_blits",
                        "skipped_maps",
                        "context_stops",
                        "programs_refused",
                    ]:
                        assert r["counts"][k] == 0
            marks = [t[0] for t in a["coverage"]]
            assert sum(marks) > 0
            _, w, h, s, width, _, seed, _ = a["case"]
            out.append(
                [
                    label,
                    w,
                    h,
                    s,
                    width,
                    seed,
                    stride,
                    len(marks),
                    min(marks),
                    max(marks),
                    sum(marks),
                    sum(bool(r["counts"]) for r in variants),
                ]
            )
    with (p["PLOTS"] / "reach.csv").open("w", newline="") as f:
        writer = csv.writer(f, lineterminator="\n")
        writer.writerow(
            "series width height scene size seed builds views min_pixels max_pixels marked_pixels launches_with_metrics".split()
        )
        writer.writerows(out)


def images():
    def get(name):
        _, rows = g["read"](d / (name + ".jsonl"))
        return {tuple(r["case"]): r["image"] for r in rows}

    m, t = get("maskdiag"), get("alldiag")
    with (p["PLOTS"] / "images.csv").open("w", newline="") as f:
        w = csv.writer(f, lineterminator="\n")
        w.writerow(
            "game width height comparison frames equal equal_200_900 max_mean_difference".split()
        )
        for (game, width, height, settings, build), a in m.items():
            if build != "base":
                continue
            key = (game, width, height, settings)
            b = t[*key, "base"]
            for tag, x, y in [
                ("base-base", a, b),
                ("base-mask2", a, m[*key, "mask2"]),
                ("base-all1", b, t[*key, "all1"]),
            ]:
                frames = list(zip(x, y, strict=True))
                assert len(frames) == 6 and all(left[:3] == r[:3] for left, r in frames)
                eq = [int(left[0]) for left, r in frames if left[3] == r[3]]
                maxgap = max(
                    abs(int(left[k]) - int(r[k]))
                    for left, r in frames
                    for k in [4, 5, 6]
                ) / (width * height)
                w.writerow(
                    [
                        game,
                        width,
                        height,
                        tag,
                        len(x),
                        len(eq),
                        sum(200 <= i <= 900 for i in eq),
                        round(maxgap, 6),
                    ]
                )


if __name__ == "__main__":
    images()
    masks()
