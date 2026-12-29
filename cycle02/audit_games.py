# SPDX-License-Identifier: MIT
"""Check VAIO measurements offline. Run from directory holding sources and data/."""
import ast
import hashlib
import json
import math
import re
import sys
from collections import defaultdict
from pathlib import Path
from statistics import median

ROOT = Path(__file__).resolve().parent


def read(name):
    logs = ROOT / "data"
    if not logs.is_dir():
        logs = ROOT.parent / "data"
    raw = (logs / (name + ".jsonl")).read_text(encoding="utf-8")
    rows = [json.loads(s) for s in raw.splitlines()]
    begin, end = rows[0], rows[-1]
    assert begin["event"] == "begin" and end["event"] == "restored"
    assert (end["xf"], end["debug"], end["mode"]) == ("true", "0", "1600x768")
    assert all(r["event"] in {"result", "ready", "cool"} for r in rows[1:-1])
    cfg = begin["config"]
    results = [r for r in rows if r["event"] == "result"]
    assert [r["case"] for r in results] == cfg["cases"]
    assert cfg["debug"] == (80 if cfg["metrics"] else 0)
    for r in results:
        assert all(0 < t < 72000 for t in r["temp"])
        assert (name.startswith("stream") and r["case"][1:3] in ([640,480],[1024,768],[1600,768])) or r["case"][1:3] == ([1024, 768] if name.startswith("oasky1024") else [1600, 768])
    print(name, len(results), "runs, peak", max(max(r["temp"]) for r in results) / 1000)
    if name.startswith("stream"):
        if name.startswith("streamover"):
            assert cfg["swaps"] and cfg["stop"]==900 and cfg["cvars"]
            assert hashlib.sha256((ROOT/"cover.py").read_bytes().replace(b"\r\n", b"\n")).hexdigest()==begin["exe"]
            reference=next(ast.literal_eval(node.value) for node in ast.parse((ROOT/"cover.py").read_text()).body
                           if isinstance(node,ast.Assign) and isinstance(node.targets[0],ast.Name)
                           and node.targets[0].id=="OBASE")
            modes={0:[0,1350,26,1,1],1:[2,1350,26,1,1],2:[2,1350,26,118,53],3:[2,0,0,1,1]}
            groups=defaultdict(list)
            for r in results:
                assert r["case"][:5]==["oa",1600,768,"default","up43"]
                assert r["frames"]==700 and r["loaded"] and r["mode"]=="1600x768"
                assert r["renderer"]=="SGX535" and r["cvars"]==reference
                assert any("demo088-test1" in s for s in r["info"])
                k=r["case"][-1]
                assert r["overlap"]==[[i,k,*modes[k]] for i in (155,898)]
                gaps=r["gaps_us"][199:899]
                assert len(gaps)==700 and r["window_ns"]>0
                fps=7e11/r["window_ns"]
                groups[k].append((fps,sorted(gaps)[692]/1000))
                if cfg["metrics"]:
                    assert not any(r["skips"].values()) and len(r["image"])==6
                    assert r["window"][:2]==[200,900] and r["metrics"]["draws_gpu"]>0
                    g=r["gpu"]
                    assert g["missing"]==0
                    print(k,"store",g["store"],"2D jobs,ms",g["jobs_2d"],g["2d_ms"],"FPS",round(fps,3))
            for k,vals in sorted(groups.items()):
                print("overlap",k,len(vals),"median FPS, p99",[round(median(v),3) for v in zip(*vals)])
            return cfg,results
        assert cfg["swaps"] and cfg["cvars"] and cfg["stop"] == 900
        script = ROOT/("residency.py" if name.startswith("streammem") else "games.py")
        assert hashlib.sha256(script.read_bytes().replace(b"\r\n", b"\n")).hexdigest() == begin["exe"]
        opts = {node.targets[0].id: ast.literal_eval(node.value)
                for node in ast.parse(script.read_text(encoding="utf-8")).body
                if isinstance(node, ast.Assign) and isinstance(node.targets[0], ast.Name)
                and node.targets[0].id in ("OBASE","QBASE")}
        for r in results:
            g,w,h,v,b = r["case"]
            assert (g in ("q","oa") and v == "default" and b in ("ref2","stream2","stream15","zkeep","zkeep2","up43","chain43","store43","drop43","wide43","wc46","up46","drop46","wide46","pool46c"))
            assert r["loaded"] and r["renderer"]=="SGX535" and r["mode"]==f"{w}x{h}"
            assert r["frames"] == (700 if g=="oa" else 969)
            assert r["cvars"]==opts["OBASE" if g=="oa" else "QBASE"]
            assert any(("demo088-test1" if g=="oa" else "Playing demo from demo1.dem") in s for s in r["info"])
            assert len(r["gaps_us"][199:899])==700 and r["window_ns"]>0
            r["ms"] = r["window_ns"]/7e8
            r["speed"] = 1000/r["ms"]
            r["p99"] = sorted(r["gaps_us"][199:899])[692]/1000
            if cfg["metrics"]:
                assert not any(r["skips"].values()) and len(r["image"])==6
                assert r["window"][:2]==[200,900] and not r["gpu"]["missing"]
                assert r["metrics"]["draws_gpu"] > 0
                if name.startswith("streammem"):
                    points = dict(r["residency"])
                    assert set(range(100,901,100)) <= points.keys()
                    for key in points[200]:
                        vals = [points[i][key] for i in range(100,901,100)]
                        assert vals == sorted(vals)
                        assert points[900][key] - points[200][key] == r["metrics"].get(key,0)
                    print(b,"through frame 200 / 900",points[200],points[900])
                print(g,b, "loads",r["metrics"].get("colour_loads_sampled",0),"jobs",r["gpu"]["jobs_3d"],
                      "draws",r["metrics"]["draws_gpu"],"indices",r["metrics"]["vertices_gpu"],
                      "RGB checksums",[s[3] for s in r["image"]])
        if not cfg["metrics"]:
            pairs = defaultdict(list)
            assert len(results)%2==0
            for a,b in zip(results[::2],results[1::2]):
                control = ("chain43" if name.startswith("streamrecover") else
                           "up43" if name.startswith(("streamchain","streamstore","streamdrop")) else "ref2")
                if b["case"][4]==control: a,b=b,a
                assert a["case"][:4]==b["case"][:4] and a["case"][4]==control and b["case"][4]!=control
                pairs[a["case"][0],a["case"][1],b["case"][4]].append((a,b))
            for k,seq in pairs.items():
                print(k,"paired %", [round(100*(b["speed"]/a["speed"]-1),2) for a,b in seq])
                for rows in zip(*seq):
                    print(rows[0]["case"][4], "FPS, p99, full demo FPS",
                          [round(median(r[f] for r in rows),3) for f in ("speed","p99","fps")])
        return cfg,results
    raise ValueError(name)

if __name__ == "__main__":
    if not __debug__ or len(sys.argv) < 2:
        sys.exit("python3 -I -B audit_games.py JOURNAL_STEM ...")
    for label in sys.argv[1:]:
        read(label)
