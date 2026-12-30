# SPDX-License-Identifier: MIT
"""Check identical tile interiors and compare representative pixels in all nine scenes."""
import json
import sys
import tempfile
from pathlib import Path
import time
import subprocess as sp

D = Path(__file__).resolve().parent
sys.path.insert(0, str(D))
from desk import digest, environment, lab

assert __debug__
if (D / "guard.py").exists():
    import guard
    guard.idle()
lab.until = time.time() + 900
lab.health()
assert lab.out("sudo", "-n", "cat", lab.debug) == "0"
assert lab.out(*lab.xf) == "true" and lab.mode() == "1600x768"
libs = [D / "deskA", D / "deskB"]
lab.emit("start", kernel=lab.os.uname().release, exe=digest(D / "check"),
         drivers=[digest(next((root / "poulsback").glob("libgallium*.so"))) for root in libs])
for name in "rgb half rgba rgb_blend blend add rev mask partial".split():
    rows = []
    for root in libs:
        lab.check()
        lab.cool()
        with tempfile.TemporaryDirectory() as tmp:
            raw = sp.check_output([D / "check", name], cwd=tmp, env=environment(root, tmp),
                                  timeout=15, text=True)
            row = json.loads(next(s for s in raw.splitlines() if s.startswith('{"t0"')))
            assert "SGX535" in row["renderer"] and row["uniformity"] == 0
            assert len(bytes.fromhex(row["samples"])) == 4096
            rows.append(row)
        lab.health()
    assert rows[0]["samples"] == rows[1]["samples"]
    lab.emit("match", scene=name, samples=rows[0]["samples"],
             worst=rows[0]["worst"], uniformity=[r["uniformity"] for r in rows])
lab.emit("end")
