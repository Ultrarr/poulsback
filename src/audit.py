# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Check journals and reproduce derived files in a temporary directory, without a GPU."""

import json
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def main():
    if not __debug__:
        raise RuntimeError("Checks require Python assertions")
    files = sorted((ROOT / "data").glob("*.jsonl"))
    games = []
    n = 0
    peak = 0
    for file in files:
        rows = list(map(json.loads, file.read_text(encoding="utf-8").splitlines()))
        cfg = rows[0]["config"]
        assert rows[0]["event"] == "begin", file
        t = rows[-1]
        assert (
            t["event"] == "restored"
            and t["mode"] == "1600x768"
            and t["xf"] == "true"
            and t["debug"] == "0"
        ), file
        assert all(r["event"] in {"result", "ready", "cool"} for r in rows[1:-1]), file
        results = [r for r in rows if r["event"] == "result"]
        assert [r["case"] for r in results] == cfg["cases"], file
        for r in results:
            assert all(0 < x < 72000 for x in r["temp"]), file
            peak = max(peak, *r["temp"])
            assert not any(r.get("skips", {}).values()), file
            for k in (
                "skipped_draws",
                "skipped_clears",
                "skipped_maps",
                "skipped_blits",
                "context_stops",
                "programs_refused",
            ):
                assert not r.get("counts", {}).get(k, 0), (file, k)
        if cfg.get("swaps") and not cfg.get("profile"):
            games.append("data/" + file.name)
        n += len(results)
    print(len(files), "journals,", n, "runs, peak", peak / 1000, "C")
    with tempfile.TemporaryDirectory() as tmp:
        base = Path(tmp)
        (base / "src").mkdir()
        for f in (ROOT / "src").glob("*.py"):
            shutil.copyfile(f, base / "src" / f.name)
        shutil.copytree(ROOT / "data", base / "data")
        (base / "plots").mkdir()
        commands = [
            ["game_stats", *games],
            ["rgb"],
            ["plots"],
            ["pixels", *[f"data/pixels{i}.jsonl" for i in range(1, 6)]],
            ["blend"],
            ["compare"],
            ["cut_stats"],
            ["traffic_stats", "trafficpilot", "traffic25"],
            ["present"],
            ["area_stats"],
            ["order_stats"],
            ["verify"],
            ["integrated"],
            ["mask_order"],
            ["tex_stats"],
        ]
        for tool, *args in commands:
            subprocess.run(
                [
                    sys.executable,
                    "-I",
                    "-B",
                    "-X",
                    "utf8",
                    "src/" + tool + ".py",
                    *args,
                ],
                cwd=base,
                check=True,
                stdout=subprocess.DEVNULL,
            )

        def contents(path):
            return {
                f.name: f.read_text(encoding="utf-8")
                for f in path.iterdir()
                if f.is_file() and f.name != "profile1.csv"
            }

        new = contents(base / "plots")
        old = contents(ROOT / "plots")
        for name in new:
            if name.endswith(".svg"):
                ET.fromstring(new[name])
        changed = sorted(k for k in new.keys() | old.keys() if new.get(k) != old.get(k))
        if changed:
            raise RuntimeError("Check generated files: " + str(changed))
        print(
            "Reproduced",
            len(new),
            "files. Symbolization of profile1.csv requires the original library.",
        )


if __name__ == "__main__":
    main()
