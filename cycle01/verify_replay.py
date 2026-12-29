# SPDX-License-Identifier: MIT
"""Verify the local summary of identical-input GL replays; no trace or images needed."""
from pathlib import Path
import json,sys
root = Path(__file__).resolve().parent
logs = root/"replays" if (root/"replays").is_dir() else root.parent/"data"

def check(name):
    rows = [json.loads(s) for s in (logs/(name+".jsonl")).read_text().splitlines()]
    assert [r["event"] for r in rows] == ["begin","run","run","compare","restored"]
    begin,a,b,result,end=rows
    cfg=begin["config"]
    assert end["mode"]=="1600x768" and end["xf"]=="true" and end["debug"]=="0"
    assert [a["build"], b["build"]] == cfg["pair"]
    for r in [a,b]:
        assert r["peak"]<72000 and r["rc"]==0 and r["errors"]==0 and not any(r["skips"].values())
        assert r["counts"]["frame"]==360
    assert a["size"]==b["size"] and a["counts"]["draws_gpu"]==b["counts"]["draws_gpu"]
    assert a["counts"]["vertices_gpu"]==b["counts"]["vertices_gpu"]
    frames=360//cfg["interval"]
    assert result["sizes"]=={"1600x768":frames}
    changed=result["mismatched"]
    assert sorted(set(changed))==changed and all(1<=n<=frames for n in changed)
    assert (result["ref"]==result["test"]) == (not changed)
    if a["build"]==b["build"]:
        assert not changed
    if "delta" in result:
        d=result["delta"]
        assert [x[0] for x in d]==changed
        for _,pixels,over,peak,l1,l2,x0,y0,x1,y1 in d:
            assert 0<=x0<=x1<1600 and 0<=y0<=y1<768
            assert 0<=over<=pixels<=(x1-x0+1)*(y1-y0+1)
            assert 0<peak<=255 and pixels<=l1<=l2<=peak*l1
        print("different RGB pixels",sum(x[1] for x in d), "peak",max((x[3] for x in d),default=0))
    print(name, cfg["pair"], len(changed), "of",frames,"frames changed")
    return result
if __name__=="__main__":
    assert __debug__ and len(sys.argv)>1
    reports = {name: check(name) for name in sys.argv[1:]}
    if {"replaymask","replayall","replay43"} <= reports.keys():
        old, new = reports["replayall"], reports["replay43"]
        assert reports["replaymask"]["ref"] == reports["replaymask"]["test"] == new["ref"]
        assert all(old[k] == new[k] for k in ("ref","test","sizes","mismatched","delta"))
        print("Reproduced comparison across builds:",new["ref"][:16],new["test"][:16])
