# SPDX-License-Identifier: MIT
"""Count split causes. Diagnostic output is unsuitable for FPS comparisons."""
import ast
from collections import Counter
import hashlib
import json
from pathlib import Path
import sys

root = Path(__file__).resolve().parent
data = root / "data" if (root / "data").is_dir() else root.parent / "data"
src = (root / "packjobs.py").read_bytes().replace(b"\r\n", b"\n")
base = next(ast.literal_eval(n.value) for n in ast.parse(src).body
            if isinstance(n, ast.Assign) and getattr(n.targets[0], "id", "") == "OBASE")


def audit(name):
    rows = [json.loads(line) for line in (data / (name+".jsonl")).read_text().splitlines()]
    first, last = rows[0], rows[-1]
    assert first["event"] == "begin" and first["exe"] == hashlib.sha256(src).hexdigest()
    assert last["event"] == "restored" and (last["xf"], last["debug"], last["mode"]) == ("true", "0", "1600x768")
    assert all(r["event"] in ("ready", "cool", "result") for r in rows[1:-1])
    runs = [r for r in rows if r["event"] == "result"]
    cfg = first["config"]
    assert cfg["swaps"] and cfg["metrics"] and cfg["cvars"] and cfg["readback"]
    assert cfg["debug"] == 80 and cfg["stop"] == 900
    assert [r["case"] for r in runs] == cfg["cases"] and runs
    for r in runs:
        runtime = r["case"][4]
        assert r["case"][:4] == ["oa", 1600, 768, "default"] and runtime in cfg["libs"]
        assert r["frames"] == 700 and r["loaded"] and r["renderer"] == "SGX535"
        assert r["mode"] == "1600x768" and r["cvars"] == base
        assert any("demo088-test1" in s for s in r["info"])
        assert all(0 < t < 72000 for t in r["temp"]) and not any(r["skips"].values())
        assert len(r["image"]) == 6 and r["window"][:2] == [200, 900]
        assert r["metrics"]["draws_gpu"] > 0 and r["gpu"]["missing"] == 0
        frames = r["budgets"]
        assert [x[0] for x in frames] == list(range(201,901))
        parts = [p for _,_,pieces,_ in frames for p in pieces]
        caps = [c for _,_,_,causes in frames for c in causes]
        assert all(len(p)==8 and p[4]<=p[5] and p[6]<=128 for p in parts)
        assert all(len(c)==5 and 1<=c[0]<=7 for c in caps)
        assert all(c[3]>c[4] for c in caps if c[0]==5)
        assert all(pieces and max(p[4] for p in pieces)<=n<=sum(p[4] for p in pieces)
                   for _,n,pieces,_ in frames)
        totals = [sum(p[1] for p in pieces) for _,_,pieces,_ in frames]
        counts = sorted(n for _,n,_,_ in frames)
        holds = r["metrics"].get("texture_room_holds", 0)
        assert len(parts) == r["metrics"]["colour_loads_sampled"] == 700 + holds + len(caps)
        # The display event counter is asynchronous. Preserve any discrepancy
        # explicitly and require a full, gap-free application window separately.
        stores = r["gpu"]["store"]
        if stores != 700:
            print("NOTE:", runtime, "display stores", stores, "for 700 application intervals")
            assert abs(stores-700)==1 and r["gpu"]["jobs_2d"] < .01
        assert r["gpu"]["missing"]==0 and r["gpu"]["oom_resumes"]==0
        print("texture holds", holds, "union > 104", sum(n>104 for n in counts),
              "stream > 2 MiB with union <= 104",sum(t>2**21 and f[1]<=104 for t,f in zip(totals,frames)))
        pack = r["PB_PACK"]
        elig = r["PB_ELIG"]
        assert all(len(row) == 6 for row in elig)
        assert all(off % 4096 == span % 4096 == 0 and off+span <= 524288 and
                   0 < size <= storage <= span for off,span,storage,size in pack)
        print("binds",Counter(x[2] for x in elig),"moved",len(elig),"packed",len(pack),
              "BOs created",sum(x[0]==0 for x in pack),"total bytes padded",sum(x[1] for x in pack))
        print(runtime, "peak C", max(r["temp"])/1000, "parts", len(parts),
              "3D", r["gpu"]["jobs_3d"], "store", r["gpu"]["store"],
              "draws", sum(p[0] for p in parts), r["metrics"]["draws_gpu"])
        print("parts/frame", Counter(len(ps) for _,_,ps,_ in frames),
              "reasons", Counter(c[0] for c in caps),
              "frames without matching raster count", sum(len(ps)!=1+len(cs) for _,_,ps,cs in frames))
        print("BO limits", Counter(p[5] for p in parts), "BO failures", Counter(c[4] for c in caps if c[0]==5))
        print("distinct min/p50/p95/max", [counts[i] for i in (0,349,664,699)],
              "above 107/128", [sum(n>k for n in counts) for k in (107,128)])
        print("peak bytes part/frame",max(p[1] for p in parts),max(totals),
              "frames > 2 MiB",sum(v>2**21 for v in totals))


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) < 2:
        sys.exit("python3 -I -B audit_bo.py JOURNAL_STEM ...")
    for arg in sys.argv[1:]:
        audit(arg)
