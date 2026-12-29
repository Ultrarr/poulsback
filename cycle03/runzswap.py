# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Run on the VAIO in a private temporary directory. The JSON plan is read on stdin."""

import collections
import contextlib
import fcntl
import glob
import hashlib
import json
import os
import pathlib
import re
import signal
import subprocess as sp
import sys
import tempfile
import time

P = pathlib.Path
D = P(__file__).resolve().parent
os.environ.update(DISPLAY=":0", XAUTHORITY=os.path.expanduser("~/.Xauthority"))
xf = ["xfconf-query", "-c", "xfwm4", "-p", "/general/use_compositing"]
debug = "/sys/module/poulsback/parameters/debug"
thermal = P("/sys/class/thermal/thermal_zone0/temp")
engine = "/sys/kernel/debug/dri/0/poulsback_engine"
ac = P("/sys/class/power_supply/AC/online")


def emit(event, **fields):
    print(json.dumps(dict(event=event, **fields), separators=(",", ":")), flush=True)


def out(*args):
    return sp.check_output(args, text=True, timeout=8).strip()


def mode():
    return next(
        line.split()[0]
        for line in out("xrandr", "--current").splitlines()
        if "*" in line
    )


def setmode(m):
    if mode() != m:
        sp.check_call(
            ["xrandr", "--output", "LVDS-1", "--mode", m, "--rate", "60"], timeout=10
        )
        time.sleep(0.55)
    assert mode() == m


def temp():
    return int(thermal.read_text())


def check():
    assert int(ac.read_text()) == 1, "AC disconnected"
    assert time.time() < until, "end of run window"


def health():
    e = out("sudo", "-n", "cat", engine)
    assert re.search(r"(?m)^state ready error 0 ", e)
    assert "lost held 0 " in e and "recoveries 0 failures 0 " in e


def cool():
    check()
    if temp() >= 66500:
        emit("cool", temp=temp())
        stop = time.monotonic() + 600
        while temp() > 60000:
            check()
            assert time.monotonic() < stop, "cool timeout"
            time.sleep(10)
        emit("ready", temp=temp())


def sample(events):
    rows = out(
        "sudo",
        "-n",
        "cat",
        "/sys/kernel/debug/poulsback/metrics",
        "/sys/kernel/debug/dri/0/poulsback_flips",
    ).splitlines()
    d = {}
    for line in rows:
        a = line.split()
        if (
            len(a) == 2
            and (a[0].startswith("gpu.") or a[0] == "t_ns")
            and a[1].isdigit()
        ):
            d[a[0]] = int(a[1])
        elif len(a) >= 11 and a[1] in ("store", "vblank") and a[2] == "pipe1":
            events[int(a[0])] = (a[1], int(a[4]))
    assert all(d[k] == 0 for k in ("gpu.held", "gpu.recoveries", "gpu.error"))
    return d


def stats(samples, events, r):
    st, en = r["t0"], r["t1"]
    ss = [s for s in samples if st <= s["t_ns"] <= en]
    if len(ss) < 2:
        return {}
    a, b = ss[0], ss[-1]
    dt = (b["t_ns"] - a["t_ns"]) / 1e6

    def rate(k):
        return (b[k] - a[k]) * r["ms"] / dt

    ev = sorted((i, k, t) for i, (k, t) in events.items() if st <= t <= en)
    counts = collections.Counter(t[1] for t in ev)
    ret = {
        k: round(rate("gpu." + k), 4)
        for k in (
            "jobs_3d",
            "jobs_2d",
            "jobs_3d_raster_only",
            "ta_pages",
            "oom_resumes",
        )
    }
    for key in ("3d_core", "ta", "3d", "2d"):
        ret[key + "_ms"] = round(rate("gpu." + key + "_busy_ns") / 1e6, 5)
    for key in ("3d", "2d"):
        count = rate("gpu.fence_" + key + ".count")
        if count:
            ret[key + "_fence_ms"] = round(
                rate("gpu.fence_" + key + ".sum_ns") / count / 1e6, 5
            )
    ret.update(
        store=counts["store"],
        vb=counts["vblank"],
        missing=ev[-1][0] - ev[0][0] + 1 - len(ev) if ev else 0,
    )
    return ret


def metrics(path):
    paths = glob.glob(str(path) + ".*")
    if not paths:
        return {}
    rows = list(map(json.loads, open(paths[0])))
    a, b = rows[0], rows[-1]
    n = b["frame"] - a["frame"]
    for k in [
        "skipped_draws",
        "skipped_maps",
        "skipped_blits",
        "skipped_clears",
        "context_stops",
        "programs_refused",
    ]:
        if b.get(k):
            raise RuntimeError((k, b[k]))
    return {
        k: round((b[k] - a[k]) / n, 4)
        for k in b
        if (
            k
            in (
                "draws_gpu",
                "vertices_gpu",
                "cpu_ns_vertex_gpu",
                "cpu_calls_vertex_gpu",
                "mask_changes",
                "sampled_vertices_f12",
                "sampled_draws_f12",
                "sampled_draws_f5",
                "sampled_draws_f20",
                "sampled_draws_f22",
                "open_joins",
                "shadow_copy_bytes",
                "upload_bytes",
                "mask_pixels",
                "colour_chained_draws",
                "colour_loads_draw",
                "colour_loads_covered",
                "colour_loads_sampled",
                "target_copy_bytes",
                "skipped_draws",
                "skipped_maps",
                "skipped_blits",
                "skipped_clears",
                "context_stops",
                "programs_refused",
            )
            and n > 0
        )
    }


def setdebug(value):
    sp.run(
        ["sudo", "-n", "tee", debug],
        input=str(value) + "\n",
        text=True,
        stdout=sp.DEVNULL,
        timeout=6,
        check=True,
    )


@contextlib.contextmanager
def load_process(case, tmp):
    """Run a bounded companion only during this trial."""
    rows = []
    if len(case) <= 8:
        yield rows
        return
    assert len(case) == 10 and case[8] in (0, 8, 256, 16384) and case[9] in (25, 50)
    with tempfile.TemporaryFile(dir=tmp) as stream:
        p = sp.Popen(
            [str(D / "traffic"), str(case[8]), str(case[9]), str(os.getpid())],
            stdin=sp.DEVNULL,
            stdout=stream,
            cwd=tmp,
        )
        try:
            yield rows
        finally:
            if p.poll() is None:
                p.terminate()
            try:
                p.wait(timeout=3)
            except sp.TimeoutExpired:
                p.kill()
                p.wait(timeout=3)
        if p.returncode:
            raise RuntimeError(f"traffic process exited {p.returncode}")
        stream.seek(0)
        rows.extend([list(map(int, s.split())) for s in stream.readlines()])


def load_window(ticks, row):
    window = [x for x in ticks if row["t0"] <= x[0] <= row["t1"]]
    assert len(window) > 20
    a, b = window[0], window[-1]
    dt = b[0] - a[0]
    assert dt > 0.8 * (row["t1"] - row["t0"])
    return dict(
        first=a,
        last=b,
        records=len(window),
        cpu_pct=round(100 * (b[1] - a[1]) / dt, 3),
        copy_MB_s=round(1000 * (b[2] - a[2]) / dt, 3),
    )


def present(output):
    entries = [
        list(map(int, line.split()[1:]))
        for line in output.splitlines()
        if line.startswith("PBMODE ")
    ]
    assert entries and all(len(r) == 5 and r[0] == sum(r[1:]) for r in entries)
    return entries[-1]


def one(case, tmp):
    target, w, h, scene, layers, length, serial = case[:7]
    runtime = case[7] if len(case) > 7 else "stock"
    assert re.fullmatch(r"[a-zA-Z0-9_-]+", runtime)
    setmode(("%dx%d" % (w, h)) if target == "window" else native)
    assert out(*xf) == "false"
    check()
    health()
    env = dict(
        os.environ,
        HOME=tmp,
        XDG_CACHE_HOME=tmp,
        MESA_SHADER_CACHE_DIR=tmp,
        vblank_mode="0",
    )
    env.pop("PB_TEST_COPY", None)
    if runtime == "pres_copy":
        runtime = "pres"
        env["PB_TEST_COPY"] = "1"
    if runtime != "stock":
        root = str(D / runtime)
        assert (P(root) / "libGLX_poulsback.so.0").is_file()
        env.update(
            LD_LIBRARY_PATH=root + ":" + root + "/poulsback",
            LIBGL_DRIVERS_PATH=root + "/dri",
            __GLX_VENDOR_LIBRARY_NAME="poulsback",
        )
    if cfg.get("metrics"):
        env["POULSBACK_METRICS"] = tmp + "/counts"
    if cfg.get("trace"):
        env["POULSBACK_TRACE"] = "1"
    assert cfg["binary"] == "zswap" and scene in ("keep","drop","normal","both")
    env["poulsback_drop_swapped_depth"] = "true" if scene in ("drop","both") else "false"
    env["poulsback_keep_swapped_depth"] = "true" if scene in ("keep","both") else "false"
    env.pop("vblank_mode",None)
    lib=next((P(root)/"poulsback").glob("libgallium*.so"))
    assert hashlib.sha256(lib.read_bytes()).hexdigest() == cfg["libs"][runtime]
    cmd = [str(D / cfg.get("binary", "fill2"))] + (
        [scene] if cfg.get("binary") == "check" else list(map(str, case[:7]))
    )
    cube = cfg.get("binary") == "poulscube"
    if cube:
        assert (
            target == "window"
            and scene == "cube"
            and length % 1000 == 0
            and 4000 <= length <= 30000
        )
        cmd = [
            str(D / "poulscube"),
            "-geometry",
            f"{w}x{h}",
            "-fullscreen",
            "-swapinterval",
            "0",
            "-duration",
            str(length // 1000),
            "-info",
        ]
    samples = []
    events = {}
    temps = [temp()]
    load = os.getloadavg()[0]
    stamp = time.monotonic()
    reason = None
    with tempfile.TemporaryFile(dir=tmp) as f, load_process(case, tmp) as load_ticks:
        launch_ns = time.monotonic_ns()
        p = sp.Popen(
            cmd,
            env=env,
            cwd=tmp,
            stdout=f,
            stderr=sp.STDOUT,
            stdin=sp.DEVNULL,
            start_new_session=True,
        )
        try:
            while p.poll() is None:
                check()
                temps.append(temp())
                if temps[-1] >= 72000:
                    reason = "heat"
                    break
                if time.monotonic() - stamp > length / 1000 + 22:
                    reason = "timeout"
                    break
                if cfg["debug"]:
                    samples.append(sample(events))
                try:
                    p.wait(0.19 if cfg["debug"] else 0.28)
                except sp.TimeoutExpired:
                    pass
        finally:
            if p.poll() is None:
                os.killpg(p.pid, signal.SIGTERM)
                try:
                    p.wait(5)
                except sp.TimeoutExpired:
                    os.killpg(p.pid, signal.SIGKILL)
                    p.wait(5)
        exit_ns = time.monotonic_ns()
        if cfg["debug"]:
            sample(events)
        f.seek(0)
        output = f.read().decode("utf-8", "replace")
    health()
    if reason == "heat":
        emit("interrupted", case=case, reason=reason, temp=max(temps))
        return False
    if p.returncode != 0 or reason:
        emit(
            "invalid",
            case=case,
            rc=p.returncode,
            reason=reason,
            tail=output[-480:],
            temp=max(temps),
            diagnostic=[
                line
                for line in output.splitlines()
                if "refused" in line or "invalid" in line
            ][:5],
        )
        if p.returncode in (3, 4) and cfg.get("skip_unsupported"):
            return True
        raise RuntimeError("invalid trial")
    if cube:
        con = next(
            s for s in output.splitlines() if s.startswith('{"poulscube_summary":')
        )
        result = json.loads(con)["poulscube_summary"]
        assert (
            result["window"] == f"{w}x{h}"
            and result["swapinterval"] == 0
            and result["effect"]
        )
        assert result["seconds"] >= length / 1000 - 0.002 and result["frames"] > 0
        gpu = (
            next(s for s in output.splitlines() if s.startswith("GL_RENDERER"))
            .split("=", 1)[1]
            .strip()
        )
        assert "SGX535" in gpu
        row = dict(
            t0=launch_ns,
            t1=exit_ns,
            cube=result,
            ms=1000 / result["fps"],
            frames=result["frames"],
            renderer=gpu,
        )
    else:
        row = json.loads(
            next(line for line in output.splitlines() if line.startswith('{"t0":'))
        )
    if runtime == "pres":
        row["present"] = present(output)
    if len(case) > 8:
        row["traffic"] = load_window(load_ticks, row)
    if cfg.get("trace"):
        row["fragments"] = list(
            dict.fromkeys(
                line.split("fs: variant ", 1)[1]
                for line in output.splitlines()
                if "fs: variant " in line
            )
        )[:16]
        row["link"] = list(
            dict.fromkeys(
                line
                for line in output.splitlines()
                if line.startswith(("PB_LINK ", "PB_IR "))
            )
        )[:65]
        row["vertices"] = list(
            dict.fromkeys(
                line.split("vs: program ", 1)[1]
                for line in output.splitlines()
                if "vs: program " in line
            )
        )[:4]
    if re.search(r"poulsback: refused|skipped draw|context stopped", output, re.I):
        emit(
            "refused",
            case=case,
            messages=[
                line[:300]
                for line in output.splitlines()
                if re.search("refused|skipped draw|context stopped", line, re.I)
            ][:5],
        )
        raise RuntimeError("refusal")
    visible=[]
    group=None
    totals=collections.Counter()
    for line in output.splitlines():
        if line.startswith("ZBEGIN "):
            assert group is None
            group=[int(line.split()[1]),[]]
        elif line.startswith("ZSWAP "):
            flags=list(map(int,line.split()[1:]))
            assert len(flags)==11 and all(f in (0,1) for f in flags)
            totals["".join(map(str,flags))]+=1
            if group is not None: group[1].append(flags)
        elif line.startswith("ZEND "):
            seq,errors,red,previous=map(int,line.split()[1:])
            assert group is not None and seq==group[0]
            visible.append([*group,errors,red,previous])
            group=None
    assert len(visible)==8 and group is None
    row["visible"]=visible
    row["plans"]=dict(totals)
    emit(
        "result",
        case=case,
        stats=stats(samples, events, row) if samples else {},
        counts=metrics(tmp + "/counts"),
        temp=[temps[0], max(temps), temp()],
        load=round(load, 2),
        **row,
    )
    return True


def main():
    global cfg, until, native
    if not __debug__:
        raise RuntimeError("Assertions must be enabled")
    cfg = json.load(sys.stdin)
    until = cfg["deadline"]
    assert cfg.get("binary", "fill2") in (
        "fill",
        "fill2",
        "fill3",
        "area",
        "texwalk",
        "texreuse",
        "texbc",
        "streamcheck",
        "zequal",
        "zswap",
        "memrate",
        "order",
        "reach",
        "cut",
        "check",
        "poulscube",
    )
    if cfg.get("binary") == "check":
        assert not cfg["debug"]
    lock = open(D / "lab.lock", "a")
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    native = mode()
    old = out(*xf)
    dbg = out("sudo", "-n", "cat", debug)
    assert (
        native == "1600x768"
        and old == "true"
        and dbg == "0"
        and cfg["debug"] in [0, 80]
    )
    check()
    health()
    for sig in (signal.SIGHUP, signal.SIGTERM):
        signal.signal(sig, lambda s, f: sys.exit(1))
    emit(
        "begin",
        kernel=os.uname().release,
        config=cfg,
        exe=hashlib.sha256((D / cfg.get("binary", "fill2")).read_bytes()).hexdigest(),
        ac=int(ac.read_text()),
        temp=temp(),
    )
    try:
        sp.check_call(xf + ["-s", "false"])
        time.sleep(0.7)
        if cfg["debug"]:
            setdebug(cfg["debug"])
        for idx, case in enumerate(cfg["cases"]):
            for attempt in range(3):
                cool()
                with tempfile.TemporaryDirectory(dir=D) as tmp:
                    if one(case, tmp):
                        break
            else:
                raise RuntimeError("repeated heat limit")
    finally:
        try:
            if cfg["debug"]:
                setdebug(dbg)
        finally:
            try:
                setmode(native)
            finally:
                sp.check_call(xf + ["-s", old])
        emit(
            "restored",
            mode=mode(),
            xf=out(*xf),
            debug=out("sudo", "-n", "cat", debug),
            temp=temp(),
        )


if __name__ == "__main__":
    main()
