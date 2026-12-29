# SPDX-License-Identifier: MIT
"""Inspect the work done by each candidate separately from measured frame rates."""
from collections import Counter
from pathlib import Path
import hashlib
import json
import sys
from statistics import median

root = Path(__file__).resolve().parent
folder = root / "data"
assert __debug__


def load(path):
    return [json.loads(s) for s in path.read_text(encoding="utf-8").splitlines()]


def rgb():
    path = root.parent / "cycle02" / "replays" / "rgbpr46.jsonl"
    if not path.exists():
        path = root.parent / "data" / "rgbpr46.jsonl"
    base = next(r for r in load(path) if r.get("build") == "pool46c")
    assert len(base["frames"]) == 360
    for name, variants in [("rgbhold47", ["hold47"]), ("rgbpack47", ["pack47c", "pack4m"])]:
        begin, *events, end = load(root / "replays" / (name+".jsonl"))
        assert begin["event"] == "begin" and end["event"] == "restored"
        assert begin["exe"] == hashlib.sha256((root/"stream_rgb.py").read_bytes().replace(b"\r\n", b"\n")).hexdigest()
        assert (end["mode"],end["debug"],end["xf"]) == ("1600x768","0","true")
        assert begin["config"]["interval"] == 1
        assert list(begin["config"]["libs"]) == variants
        assert [r["build"] for r in events if r["event"]=="run"] == variants
        for r in events:
            if r["event"] in ("cool","ready"):
                continue
            assert r["event"] == "run" and r["errors"] == r["rc"] == 0
            assert 0 < r["peak"] < 72000 and not any(r["skips"].values())
            assert r["counts"]["vertices_gpu"] == base["counts"]["vertices_gpu"]
            assert r["counts"]["draws_gpu"] and r["counts"]["frame"] == 360
            assert r["frames"] == base["frames"] and r["rgb"] == base["rgb"]
            print(r["build"],"RGB identical",len(r["frames"]),"loads",r["counts"]["colour_loads_sampled"])


def totals(name):
    rows = load(folder / (name+".jsonl"))
    assert rows[-1]["event"] == "restored"
    for r in rows:
        if r["event"] != "result":
            continue
        data = r["PB_PACK"]
        sizes, part = [], 0
        for off,span,storage,pixels in data:
            if off==0:
                if part: sizes.append(part)
                part=0
            assert off==part and 0<pixels<=storage<=span and span%4096==0
            part+=span
            assert part<=524288
        if part: sizes.append(part)
        frames = r["budgets"]
        assert len(frames)==700
        print(r["case"][4], "ranges",len(data),"packs",len(sizes),
              "total occupied/reserved",sum(sizes),len(sizes)*524288,
              "peak BOs",max(row[1] for row in frames),
              "parts",Counter(len(row[2]) for row in frames),
              "peak stream",max(sum(p[1] for p in row[2]) for row in frames))


def blocks():
    rows = load(folder/"obspack47.jsonl")
    assert rows[-1]["event"]=="restored"
    results = [r for r in rows if r["event"]=="result"]
    assert len(results)==16
    keys = ["pool46c","hold47","pack47c","pack4m"]
    groups = [{r["case"][4]: (7e11/r["window_ns"],sorted(r["gaps_us"][199:899])[692]/1000)
               for r in results[i:i+4]} for i in range(0,16,4)]
    for key in keys:
        data = [g[key] for g in groups]
        print(key,"min/median/max FPS and p99",
              [[round(f(v),4) for f in (min,median,max)] for v in zip(*data)])
    for a,b in list(zip(keys,keys[1:]))+[(keys[0],keys[-1])]:
        print(a,b,"delta FPS, p99 relative to medians",
              [round(100*(median(g[b][i] for g in groups)/median(g[a][i] for g in groups)-1),3)
               for i in (0,1)])

rgb()
totals("packdiag47")
if "--full" in sys.argv:
    totals("packfinal47")
    blocks()
