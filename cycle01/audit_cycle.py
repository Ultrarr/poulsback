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
    if name.startswith("zequal"):
        assert cfg["binary"]=="zequal" and cfg["debug"]==80
        for r in results:
            assert r["z"]==24 and "SGX535" in r["renderer"]
            assert r["case"][7] in ("ref2","stream2","zkeep","zkeep2","up43","chain43","store43")
            assert r["counts"]["draws_gpu"] > 0 and r["frames"] > 0
            assert r["err"][0]==r["err"][1] and 0<=r["err"][0]<=1600*768
            c=r["counts"]
            assert not any(c.get(t) for t in ("skipped_draws","skipped_maps","skipped_blits","skipped_clears","context_stops","programs_refused"))
            assert not r["stats"]["missing"]
            print(r["case"][7],r["case"][4],r["z"],round(r["stats"]["jobs_3d"],2),r["err"],r["frames"])
        return cfg,results
    if name.startswith("grid"):
        assert cfg["binary"]=="streamcheck"
        buckets=defaultdict(list)
        for r in results:
            assert r["err"] == [0,0] and r["z"]>=16 and "SGX535" in r["renderer"]
            k=(r["case"][4],r["case"][7])
            buckets[k].append(r["ms"])
            if cfg["metrics"]:
                c=r["counts"]
                assert not any(c.get(t) for t in ("skipped_draws","skipped_maps","skipped_blits","skipped_clears","context_stops","programs_refused"))
                assert c["draws_gpu"] > 0 and not r["stats"]["missing"]
                print(k,r["ms"],r["stats"]["jobs_3d"],c.get("colour_loads_sampled",0),c["vertices_gpu"])
        if not cfg["metrics"]:
            for k,v in sorted(buckets.items()):
                print(k,len(v),round(median(v),3))
        return cfg,results
    if name.startswith("stream"):
        assert cfg["swaps"] and cfg["cvars"] and cfg["stop"] == 900
        script = ROOT/"games.py"
        assert hashlib.sha256(script.read_bytes().replace(b"\r\n", b"\n")).hexdigest() == begin["exe"]
        opts = {node.targets[0].id: ast.literal_eval(node.value)
                for node in ast.parse(script.read_text(encoding="utf-8")).body
                if isinstance(node, ast.Assign) and isinstance(node.targets[0], ast.Name)
                and node.targets[0].id in ("OBASE","QBASE")}
        for r in results:
            g,w,h,v,b = r["case"]
            assert (g in ("q","oa") and v == "default" and b in ("ref2","stream2","stream15","zkeep","zkeep2","up43","chain43","store43"))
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
                print(g,b, "loads",r["metrics"].get("colour_loads_sampled",0),"jobs",r["gpu"]["jobs_3d"],
                      "draws",r["metrics"]["draws_gpu"],"indices",r["metrics"]["vertices_gpu"],
                      "RGB checksums",[s[3] for s in r["image"]])
        if not cfg["metrics"]:
            pairs = defaultdict(list)
            assert len(results)%2==0
            for a,b in zip(results[::2],results[1::2]):
                control="up43" if name.startswith(("streamchain","streamstore")) else "ref2"
                if b["case"][4]==control: a,b=b,a
                assert a["case"][:4]==b["case"][:4] and a["case"][4]==control and b["case"][4]!=control
                pairs[a["case"][0],a["case"][1],b["case"][4]].append((a,b))
            for k,seq in pairs.items():
                print(k,"paired %", [round(100*(b["speed"]/a["speed"]-1),2) for a,b in seq])
                for rows in zip(*seq):
                    print(rows[0]["case"][4], "FPS, p99, full demo FPS",
                          [round(median(r[f] for r in rows),3) for f in ("speed","p99","fps")])
        return cfg,results
    if name.startswith("capture"):
        assert results[0]["size_bytes"]>100000 and results[0]["swaps"]>=500
        assert results[0]["loaded"] and results[0]["renderer"]=="SGX535"
        print("trace length", results[0]["size_bytes"], "swaps",results[0]["swaps"])
        return cfg,results
    if name.startswith("capdiag"):
        from collections import Counter
        assert cfg["metrics"] and cfg["job_sites"] and cfg["readback"]
        assert hashlib.sha256((ROOT/("scap.py" if name=="capdiag3" else "caps.py")).read_bytes().replace(b"\r\n", b"\n")).hexdigest() == begin["exe"]
        for r in results:
            assert r["case"][3:] == ["default", ("scap" if name=="capdiag3" else "capacity")] and r["renderer"] == "SGX535" and r["loaded"]
            assert r["window"][:2] == [200,900] and not any(r["skips"].values())
            assert len(r["image"]) == 6 and sum(n for n,key in r["sequences"]) == 700
            assert sum(row[0] for row in r["jobs"]) == sum(n*len(key) for n,key in r["sequences"])
            print(r["case"], r["jobs"][:5], Counter(row[1] for row in r["limits"]), r["limits"][:3])
        return cfg,results
    if name.startswith("jobdiag"):
        assert cfg["metrics"] and cfg["job_sites"] and cfg["readback"]
        assert hashlib.sha256((ROOT/"jobsites.py").read_bytes().replace(b"\r\n", b"\n")).hexdigest() == begin["exe"]
        for r in results:
            assert r["case"][3:] == ["default", "jobs"] and r["renderer"] == "SGX535" and r["loaded"]
            assert r["window"][:2] == [200,900] and not any(r["skips"].values())
            assert len(r["image"]) == 6 and sum(n for n,key in r["sequences"]) == 700
            assert sum(row[0] for row in r["jobs"]) == sum(n*len(key) for n,key in r["sequences"])
            print(r["case"],r["jobs"][:12],r["sequences"][:4])
        return cfg,results
    if cfg.get("swaps"):
        assert cfg["stop"] == 900 and cfg["cvars"]
        script = ROOT / ("oaload.py" if name.startswith("oaload") else "sky.py" if name.startswith("oasky") else "ext.py" if name.startswith("oaext") else
                         "slots.py" if cfg.get("slot_test") else "games.py")
        assert hashlib.sha256(script.read_bytes().replace(b"\r\n", b"\n")).hexdigest() == begin["exe"]
        opts = {node.targets[0].id: ast.literal_eval(node.value)
                for node in ast.parse(script.read_text(encoding="utf-8")).body
                if isinstance(node, ast.Assign) and isinstance(node.targets[0], ast.Name)
                and node.targets[0].id in ("OBASE", "OOPTIONS")}
        for r in results:
            game, w, h, profile, driver = r["case"]
            assert (game, driver) == ("oa", "installed")
            assert r["loaded"] and r["mode"] == f"{w}x{h}" and r["renderer"] == "SGX535"
            assert r["frames"] == 700 and r["swap_interval"] == [200, 900]
            assert any("demos/demo088-test1.dm_71" in s for s in r["info"])
            assert r["cvars"] == opts["OBASE"] | opts["OOPTIONS"][profile]
            gaps = r["gaps_us"][199:899]
            assert len(gaps) == 700 and abs(sum(gaps)*1000-r["window_ns"]) <= 350000
            r["p99"] = sorted(gaps)[math.ceil(.99 * len(gaps)) - 1] / 1000
            assert abs(r["fps"] - 7e11 / r["window_ns"]) < 0.00001
            if cfg["metrics"]:
                assert r["window"][:2] == [200, 900] and abs(r["hz"] - 59.774) < .01
                assert r["skips"] and not any(r["skips"].values()) and len(r["image"]) == 6
                m = r["metrics"]
                samples = [round(m.get(k, 0)/700, 2) for k in
                           ("draws_gpu", "sampled_draws_f12", "sampled_draws_f4", "sampled_draws_f2")]
                print(profile, "draws, f12, f4, f2", samples, "images", r["textures"])
                if "storage" in r:
                    assert sum(t[2] for t in r["storage"]) == sum(t[4] for t in r["textures"])
                    assert sum(t[3] for t in r["storage"]) == sum(t[5] for t in r["textures"])
                    print("  storage", r["storage"], {k:v for k,v in m.items() if k.startswith("sampled_draws_f")})
                if cfg.get("slot_test"):
                    assert len(r["slots"]) == 1
                    row = r["slots"][0]
                    assert row[:3] == [0, 16, 0] and 0 < row[3] <= 16 and row[10:] == [0, 0]
                    names = [re.search(r"128x +128 +RGB .*\*lightmap(\d+)$", s)
                             for s in r["lightmaps"]]
                    assert sorted(int(k.group(1)) for k in names if k) == list(range(16))
                    if profile == "tex16":
                        assert [8, 8, 8, 0, 16, 262144] in r["textures"]
                        assert row[7] + row[9] == m["sampled_vertices_f12"]
                    if profile == "rgb5":
                        assert all(t[0] < 8 for t in r["textures"])
                        assert not m.get("sampled_draws_f12")
                    print("  lightmaps", len(r.get("lightmaps", [])), "GL", r["slots"])
    else:
        for r in results:
            assert cfg["binary"] in ("texbc", "layers") and r["err"] == [0, 0]
            assert "SGX535" in r["renderer"] and r["case"][7] == "stock"
            assert abs((r["t1"] - r["t0"])/1e6 / r["frames"] - r["ms"]) < .000001
            if cfg["metrics"]:
                c = r["counts"]
                assert not any(c.get(k) for k in ("skipped_draws", "skipped_maps", "skipped_blits",
                               "skipped_clears", "context_stops", "programs_refused"))
                scene = r["case"][3]
                calls = 2 if scene.startswith("p") else 1
                assert .95 < c["draws_gpu"]/calls < 1.1 and not r["stats"]["missing"]
                assert not r["stats"]["jobs_2d"]
                if cfg["binary"] == "layers":
                    expected = defaultdict(int)
                    for code in ([scene[2]] if scene.startswith("s") else scene[1:3]):
                        expected[{"8":12,"4":5,"r":20}[code]] += 1
                    for k in (12,5,20,22):
                        assert abs(c.get("sampled_draws_f"+str(k),0) - c["draws_gpu"] * expected[k]/calls) < .01
                    assert r["fragments"]
                elif cfg.get("trace"):
                    fmt = {"8":12, "4":5, "r":20, "a":20, "d":22}[r["case"][3][-1]]
                    assert c["sampled_draws_f"+str(fmt)] == c["draws_gpu"]
                    assert len(r["fragments"]) == 1 and r["fragments"][0].endswith("1 instructions: a0000000:28a50001")
            if len(r["case"]) == 10:
                tr = r["traffic"]
                assert tr["records"] > 10
                assert (tr["copy_MB_s"] > 0) == bool(r["case"][8])
    if name.startswith("oaload"):
        assert [r["worker_kib"] for r in results] == cfg["workers"]
        samples = defaultdict(list)
        for r in results:
            tr = r["traffic"]
            kb = r["worker_kib"]
            assert tr["records"] > 100 and 0 < tr["cpu_pct"] < 20
            assert (tr["copy_MB_s"] > 0) == (kb > 0)
            assert tr["last"][0] - tr["first"][0] > .95*r["window_ns"]
            samples[r["case"][3],kb].append([r["fps"], r["p99"], tr["cpu_pct"], tr["copy_MB_s"]])
        for k,seq in sorted(samples.items()):
            print(k, len(seq), "FPS p99 cpu% MB/s", [round(median(v),3) for v in zip(*seq)])
        if name == "oaloadab":
            assert len(samples)==6 and all(len(seq)==6 for seq in samples.values())
            for j in range(0,36,6):
                assert set((r["case"][3], r["worker_kib"]) for r in results[j:j+6]) == set(samples)
            for j in range(6):
                assert set((r["case"][3], r["worker_kib"]) for r in results[j::6]) == set(samples)
    elif name.startswith("oasky") and not cfg["metrics"]:
        order = [r["case"][3] for r in results]
        seq = ["off32", "sky", "skybc", "sky16bc"]
        assert len(order) == 16
        blocks = []
        for j in range(0,16,4):
            b = {r["case"][3]:r for r in results[j:j+4]}
            assert set(b) == set(seq)
            blocks.append(b)
        for k in range(4):
            assert set(order[k::4]) == set(seq)
        for i,x in enumerate(seq):
            fps = median(b[x]["fps"] for b in blocks)
            p99 = median(b[x]["p99"] for b in blocks)
            print(x,"median FPS, p99 ms",round(fps,3),round(p99,3))
            for ref in dict.fromkeys((seq[0], seq[i-1])):
                if not i: break
                delta = [round(100*(b[x]["fps"]/b[ref]["fps"]-1),2) for b in blocks]
                print("  vs",ref,delta)
    elif cfg.get("swaps") and not cfg["metrics"]:
        pairs = defaultdict(list)
        assert len(results) % 2 == 0
        for a, b in zip(results[::2], results[1::2]):
            if a["case"][3] in ("rgb5","on16","on32"):
                a, b = b, a
            key = (a["case"][3], b["case"][3])
            assert key in (("tex16","rgb5"), ("off16","on16"), ("off32","on32"))
            pairs[key].append((a, b))
        for k, seq in pairs.items():
            delta = [round(100*(b["fps"]/a["fps"]-1), 3) for a,b in seq]
            print(k,"pair FPS changes (%)", delta)
            for label, rows in zip(k,zip(*seq)):
                print(label,"median FPS, p99 ms",round(median(x["fps"] for x in rows),3),
                      round(median(x["p99"] for x in rows),3))
    elif cfg.get("binary") == "layers":
        buckets = defaultdict(list)
        for r in results:
            buckets[r["case"][3], r["case"][4]].append(r["ms"])
        for scene in sorted(set(k[0] for k in buckets)):
            print(scene, [(k, len(a), round(median(a), 3)) for (s,k), a in sorted(buckets.items()) if s==scene])
    elif name == "texbcab":
        buckets = defaultdict(list)
        for r in results:
            case = r["case"]
            buckets[case[4],case[8],case[3][-1]].append(r["ms"])
        assert len(buckets) == 25 and all(len(seq) == 4 for seq in buckets.values())
        print("Median ms/frame in order RGBA8 RGB565 DXT1-RGB DXT1-RGBA DXT5")
        for s,w in [(1,0),(1,16384),(2,0),(4,0),(4,16384)]:
            print(s,w,[round(median(buckets[s,w,t]),4) for t in "84rad"])
    return cfg, results


if __name__ == "__main__":
    if not __debug__ or len(sys.argv) < 2:
        sys.exit("python3 -I -B audit_cycle.py JOURNAL_STEM ...")
    for label in sys.argv[1:]:
        read(label)
