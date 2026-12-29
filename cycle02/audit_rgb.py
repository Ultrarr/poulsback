# SPDX-License-Identifier: MIT
"""Validate streamed OpenArena snapshots against the previous direct RGB comparison."""
import hashlib
import json
from pathlib import Path
import re
import sys

root = Path(__file__).resolve().parent
folder = root / "replays" if (root / "replays").is_dir() else root.parent / "data"
old = root.parent / "cycle01" / "replays" if folder.parent == root else folder
def rows(file):
    return [json.loads(s) for s in file.read_text().splitlines()]

def check(name):
    base = rows(old/"replay43.jsonl")
    assert base[0]["config"]["pair"] == ["up43","chain43"]
    assert base[3]["sizes"] == {"1600x768":360}
    assert base[3]["ref"] != base[3]["test"]
    ref = rows(folder/"replaywc46.jsonl")
    assert ref[3]["ref"] == ref[3]["test"] == base[3]["ref"] and not ref[3]["mismatched"]
    begin,*events,end = rows(folder/(name+".jsonl"))
    runs=[]
    cooling=False
    for e in events:
        if e["event"]=="cool":
            assert not cooling and 0 < e["temp"] < 72000
            cooling=True
        elif e["event"]=="ready":
            assert cooling and 0 < e["temp"] < 72000
            cooling=False
        else:
            assert not cooling and e["event"]=="run"
            runs.append(e)
    assert not cooling
    assert begin["event"]=="begin" and begin["config"]["interval"]==1
    assert begin["exe"]==hashlib.sha256((root/"stream_rgb.py").read_bytes().replace(b"\r\n",b"\n")).hexdigest()
    assert end["event"]=="restored" and [end[k] for k in ("xf","mode","debug")]==["true","1600x768","0"]
    assert [r["build"] for r in runs]==list(begin["config"]["libs"]) and runs
    first = runs[0]
    for r in runs:
        label=r["build"]
        assert r["event"]=="run" and r["rc"]==r["errors"]==0 and not any(r["skips"].values())
        assert 0<r["peak"]<72000 and r["counts"]["frame"]==360
        assert r["counts"]["draws_gpu"]>0 and r["counts"]["vertices_gpu"]==base[1]["counts"]["vertices_gpu"]
        assert len(r["frames"])==360 and all(re.fullmatch("[0-9a-f]{64}",d) for d in r["frames"])
        changed=sum(a!=b for a,b in zip(first["frames"],r["frames"]))
        assert (changed==0)==(first["rgb"]==r["rgb"])
        target = "ref" if label in ("up43","wc46","up46") else "test"
        print(name,label,"relative to",first["build"],changed,"of 360 frames changed, matches",target,r["rgb"]==base[3][target])
        assert r["rgb"]==base[3][target]
    if name == "rgbpr46":
        assert [r["build"] for r in runs]==["up46","drop46","wide46","pool46c"]
        for r in runs[1:]:
            assert r["frames"] == runs[1]["frames"]
            indices=[i for i,(a,b) in enumerate(zip(first["frames"],r["frames"]),1) if a!=b]
            assert indices==base[3]["mismatched"]
        print("Matched the corrected control in every frame, including the same differences from upstream.")
    return runs

if __name__=="__main__":
    assert __debug__ and len(sys.argv)>1
    for tag in sys.argv[1:]:
        check(tag)
