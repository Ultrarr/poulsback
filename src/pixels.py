# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Check the RGBA8 grid and compare all pixels, including alpha."""

import argparse
import collections
import json
from pathlib import Path


def analyze(path):
    rows = [json.loads(s) for s in Path(path).read_text().splitlines()]
    assert rows[0]["event"] == "begin" and rows[-1]["event"] == "restored"
    assert (
        rows[-1]["mode"] == "1600x768"
        and rows[-1]["xf"] == "true"
        and rows[-1]["debug"] == "0"
    )
    results = [r for r in rows if r["event"] == "result"]
    assert [r["case"] for r in results] == rows[0]["config"]["cases"]
    by = collections.defaultdict(dict)
    for r in results:
        t, w, h, s, _, _, _, build = r["case"]
        assert "SGX535" in r["renderer"] and r["uniformity"] == 0
        assert [t, w, h] == ["rgba8", 256, 256] and 0 < r["temp"][1] < 72000
        word = bytes.fromhex(r["samples"])
        assert len(word) == 1024 * 4 and build not in by[s]
        assert max(r["worst"]) <= 2
        if s in ("rgb", "rgb_blend"):
            assert all(k == 255 for k in word[3::4])
        if s == "half":
            assert all(k in (127, 128) for k in word[3::4])
        by[s][build] = word
    assert len(by) > 0
    for scene, variants in by.items():
        ref = variants["base"]
        for k, test in variants.items():
            if k == "base":
                continue
            errors = [abs(a - b) for a, b in zip(ref, test, strict=True)]
            max_rgba = [max(errors[i::4]) for i in range(4)]
            changed = [sum(bool(e) for e in errors[i::4]) for i in range(4)]
            blocks = [
                sum(any(errors[j : j + 4]) for j in range(b * 1024, (b + 1) * 1024, 4))
                for b in range(4)
            ]
            print(
                scene,
                k,
                "max RGBA",
                max_rgba,
                "changed samples by channel",
                changed,
                "changed tiles by group",
                blocks,
                "pixel count",
                sum(blocks) * 64,
            )
    print(
        len(results),
        "images",
        len(results) * 256**2,
        "pixels checked, peak",
        max(r["temp"][1] for r in results) / 1000,
        "C",
    )


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("path", nargs="+")
    for path in p.parse_args().path:
        analyze(path)
