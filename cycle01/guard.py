# SPDX-License-Identifier: MIT
"""Release the lab if a second graphics workload appears."""
from pathlib import Path
import signal
import subprocess
import sys

def occupied():
    for path in Path("/proc").glob("[0-9]*/comm"):
        try:
            name = path.read_bytes().strip().lower()
        except (OSError, PermissionError):
            continue
        if (name.endswith(b".exe") or name.startswith((b"wine", b"dpkg", b"piglit"))
                or name in (b"probe", b"shader_runner", b"glxgears", b"glmark2")):
            return True
    return False

def stop(signum, frame):
    raise SystemExit(128 + signum)

if __name__ == "__main__":
    assert __debug__ and not occupied()
    launch = sys.argv[1:]
    assert launch[0] == "python3"
    for sig in (signal.SIGHUP, signal.SIGTERM):
        signal.signal(sig, stop)
    p = subprocess.Popen(launch)
    try:
        while p.poll() is None:
            try:
                p.wait(2.0)
            except subprocess.TimeoutExpired:
                if occupied():
                    raise SystemExit("Another workload appeared")
    finally:
        if p.poll() is None:
            p.terminate()
            p.wait()
    sys.exit(p.returncode)
