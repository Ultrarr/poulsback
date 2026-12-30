# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Print a fresh plan for local builds in the current working directory."""
import hashlib
import json
import sys
import time
from pathlib import Path

log = Path(sys.argv[1])
with log.open() as f:
    begin = json.loads(next(f))
if begin["event"] != "begin":
    raise ValueError("missing experiment header")
plan = begin.get("config") or begin["cfg"]
if plan["debug"] or plan.get("binary", "fill2") not in ("fill2", "grid", "sparse", "check"):
    raise ValueError("unsupported experiment")
if sys.argv[2:] == ["--without-pages"] and "pages" in plan["libs"]:
    del plan["libs"]["pages"]
    plan["cases"] = [case for case in plan["cases"] if case[1] != "pages"]
for tree in plan["libs"]:
    if tree not in ("main", "blend", "rgb", "combo", "box", "holds", "packed", "pages"):
        raise ValueError(tree)
    lib, = (Path(tree) / "poulsback").glob("libgallium*.so")
    plan["libs"][tree] = hashlib.sha256(lib.read_bytes()).hexdigest()
plan["deadline"] = int(time.time()) + 2400
print(json.dumps(plan))
