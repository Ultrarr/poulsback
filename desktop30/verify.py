# SPDX-License-Identifier: MIT
"""Validate the logs and print A/B medians, tails and paired deltas. Python 3.9+."""
import json
import math
from pathlib import Path
from statistics import mean, median

D = Path(__file__).resolve().parent


def read(name):
    rows = list(map(json.loads, (D / (name + ".jsonl")).read_text().splitlines()))
    assert rows[0]["event"] == "start" and rows[-1] == {"event": "end"}
    return rows[0], rows[1:-1]


def summarize(field, rows):
    times = [rec[field] for rec in rows]
    assert len(set(map(len, times))) == 1
    assert min(map(min, times)) > 0
    a, b = [[t for t, r in zip(times, rows) if r["build"] == "desk" + k] for k in "AB"]
    def stats(runs):
        flat = sorted(sum(runs, []))
        return (median(map(mean, runs))/1000, flat[math.ceil(.95*len(flat))-1]/1000,
                100*sum(v > 25000 for v in flat)/len(flat))
    x, p, late = stats(a)
    y, q, slow = stats(b)
    delta = [100*(mean(v)/mean(u)-1) for u,v in zip(a,b)]
    print(f"{field:15} {len(a)}x{len(a[0])}  {x:7.3f} {y:7.3f}  {100*(y/x-1):+6.2f}%  "
          f"p95 {p:.3f} {q:.3f}  >25ms {late:.2f}% {slow:.2f}%  "
          f"faster {sum(d < 0 for d in delta)}/{len(a)}  pairs {[round(v,2) for v in delta]}")


def main():
    start, pixels = read("pixels")
    assert len(pixels) == 9 and {r["scene"] for r in pixels} == set(
        "rgb half rgba rgb_blend blend add rev mask partial".split())
    # Check the release hashes for the published data. Rebuilders may have new profiles.
    published = [
        "c9d132e2b58c4edb1020222aba32b8bc276f595cba73ad6184576446763e8fc7",
        "74bb0bd98e0cbb02df20206fac22bca1a8a58fb4871cfff9c32d994cbf685322",
    ]
    assert all(r["event"] == "match" and r["uniformity"] == [0,0]
               and len(bytes.fromhex(r["samples"])) == 4096 for r in pixels)
    assert start["drivers"][0] != start["drivers"][1]
    print("Published binaries", start["drivers"] == published)
    print("Matching RGBA8 pixels", 256*256*len(pixels))
    for scene, fields in [
        ("gl", "move redraw redraw_gl drag drag_gl toast toast_gl"),
        ("notify", "notify"),
        ("way", "opaque translucent"),
        ("back", "back back_toast"),
        ("mako", "mapped next"),
    ]:
        header, rows = read(scene)
        assert [header["drivers"][k] for k in "AB"] == start["drivers"]
        assert header["kernel"] == start["kernel"]
        assert all(r["scene"] == scene and r["event"] == "trial"
                   and r["temp"][0] <= 62000 and max(r["temp"]) < 72000 for r in rows)
        assert "".join(r["build"][-1] for r in rows) == "ABBABAABBAABABBA"
        if scene == "gl":
            fnv = rows[0]["fnv"]
            print("FNV-1a", fnv)
        if scene in ("gl","back"):
            assert all(r["fnv"] == fnv for r in rows)
        if scene == "back":
            assert len({r["binary"] for r in rows}) == 1
        if scene == "notify":
            assert not any(r["notify_gl"] for r in rows)
            print("Notification daemon mapped Gallium", {r["notify_gl"] for r in rows})
        if scene == "way":
            assert rows[0]["size"] == [960,540]
            assert rows[0]["mode"] == dict(width=1600, height=768, refresh=60000)
            assert all((r["mode"], r["size"], r["marker"]) ==
                       (rows[0]["mode"], rows[0]["size"], rows[0]["marker"]) for r in rows)
            print(rows[0]["mode"], rows[0]["size"])
        if scene == "mako":
            assert all(a <= b for r in rows for a,b in zip(r["mapped"],r["next"]))
        for field in fields.split():
            assert all(len(r[field]) == (16 if scene in ("notify","mako") else 192) for r in rows)
            summarize(field, rows)


if __name__ == "__main__":
    main()
