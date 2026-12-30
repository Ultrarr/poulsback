# SPDX-License-Identifier: MIT
"""Copy next to src/run.py, ui and the two staged driver directories on the VAIO."""
import hashlib
import json
import os
from pathlib import Path
import re
import signal
import subprocess as sp
import sys
import tempfile
import time

D = Path(__file__).resolve().parent
sys.path.insert(0, str(D))
import run as lab


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def gallium(pid, root):
    maps = Path(f"/proc/{pid}/maps").read_text()
    found = {x.split()[-1] for x in maps.splitlines() if "/libgallium" in x}
    if found:
        assert found == {str(next((root / "poulsback").glob("libgallium*.so")))}, found
    return bool(found)


def environment(root, tmp):
    return dict(os.environ, HOME=tmp, XDG_RUNTIME_DIR=tmp, XDG_CONFIG_HOME=tmp,
                XDG_DATA_HOME=tmp, XDG_CACHE_HOME=tmp, MESA_SHADER_CACHE_DIR=tmp,
                __GLX_VENDOR_LIBRARY_NAME="poulsback", LIBGL_DRIVERS_PATH=str(root / "dri"),
                LD_LIBRARY_PATH=f"{root}:{root}/poulsback", GBM_BACKENDS_PATH=str(root / "gbm"),
                __EGL_VENDOR_LIBRARY_FILENAMES=str(root / "egl_vendor.d/10_poulsback.json"),
                NO_AT_BRIDGE="1", vblank_mode="0")


def notify(root, n):
    daemon = "/usr/lib/i386-linux-gnu/xfce4/notifyd/xfce4-notifyd"
    p = sp.Popen([daemon], stdout=sp.DEVNULL)
    try:
        sp.check_call(["gdbus", "wait", "--session", "--timeout", "8",
                       "org.freedesktop.Notifications"])
        assert p.poll() is None
        data = json.loads(lab_output([D / "ui", str(p.pid), str(n)], 34))
        data["notify_gl"] = gallium(p.pid, root)
        print(json.dumps(data))
    finally:
        p.terminate()
        p.wait(timeout=4)


def lab_output(cmd, seconds):
    return sp.check_output(cmd, timeout=seconds, text=True)


def trial(scene, root, smoke):
    if scene == "notify":
        cmd = ["dbus-run-session", "--", "python3", "-IB", str(D / "desk.py"),
               "notify", str(root), "3" if smoke else "16"]
    elif scene == "back":
        cmd = [D / "back", "24" if smoke else "192"]
    elif scene == "gl":
        cmd = [D / "ui", "gl", "24" if smoke else "192"]
    elif scene == "mako":
        cmd = ["dbus-run-session", "--", "python3", "-IB", str(D / "way.py"),
               str(root), "3" if smoke else "16", "mako"]
    else:
        assert scene == "way"
        cmd = ["dbus-run-session", "--", "python3", "-IB", str(D / "way.py"),
               str(root), "24" if smoke else "192"]
    lab.check()
    lab.health()
    assert lab.mode() == "1600x768" and lab.out(*lab.xf) == "true"
    limit = time.time() + 600
    while lab.temp() > 62000:
        lab.check()
        assert time.time() < limit
        time.sleep(5)
    temps = [lab.temp()]
    with tempfile.TemporaryDirectory() as tmp, tempfile.TemporaryFile() as err, tempfile.TemporaryFile() as out:
        env = environment(root, tmp)
        start = time.monotonic()
        p = sp.Popen(cmd, cwd=tmp, env=env, start_new_session=True, stdout=out, stderr=err)
        mapped = False
        try:
            while p.poll() is None:
                lab.check()
                temps.append(lab.temp())
                assert max(temps) < 72000 and time.monotonic() - start < 80
                if scene in ("gl", "back") and not mapped:
                    mapped = gallium(p.pid, root)
                try:
                    p.wait(0.23)
                except sp.TimeoutExpired:
                    pass
        finally:
            if p.poll() is None:
                os.killpg(p.pid, signal.SIGTERM)
                try:
                    p.wait(3)
                except sp.TimeoutExpired:
                    os.killpg(p.pid, signal.SIGKILL)
                    p.wait()
            err.seek(0)
            out.seek(0)
            log = err.read().decode(errors="replace")
            data = out.read().decode(errors="replace")
            if smoke or p.returncode:
                print(log[-1800:], data[:220], file=sys.stderr, flush=True)
    lab.health()
    assert p.returncode == 0 and (scene not in ("gl","back") or mapped)
    assert not re.search("poulsback: refused|skipped draw|context stopped", log, re.I)
    if scene == "back":
        data = json.dumps(dict(json.loads(data), binary=digest(D / "back")))
    lab.emit("trial", build=root.name, scene=scene, temp=[temps[0], max(temps), lab.temp()],
             **json.loads(data))


def main():
    assert __debug__
    if sys.argv[1] == "notify":
        return notify(Path(sys.argv[2]), int(sys.argv[3]))
    smoke = sys.argv[1] == "smoke"
    assert smoke or sys.argv[1] == "bench"
    if (D / "guard.py").exists():
        import guard
        guard.idle()
    lab.until = time.time() + 3600
    assert lab.out("sudo", "-n", "cat", lab.debug) == "0"
    builds = {"A": D / "main"} if smoke else {"A": D / "deskA", "B": D / "deskB"}
    lab.emit("start", kernel=os.uname().release, ui=digest(D / "ui"),
             drivers={k: digest(next((v / "poulsback").glob("libgallium*.so"))) for k,v in builds.items()})
    for scene in sys.argv[2:]:
        for key in ("A" if smoke else "ABBABAABBAABABBA"):
            trial(scene, builds[key], smoke)
    assert lab.mode() == "1600x768" and lab.out(*lab.xf) == "true"
    lab.health()
    lab.emit("end")


if __name__ == "__main__":
    main()
