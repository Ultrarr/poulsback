# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
"""Offline QuakeSpasm and OpenArena timedemos on the VAIO X11 session."""

import fcntl
import hashlib
import json
import os
import re
import signal
import subprocess as sp
import sys
import tempfile
import time
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run as lab  # noqa: E402

D = Path(__file__).resolve().parent
QBASE = {
    "host_maxfps": "0",
    "vid_vsync": "0",
    "vid_fsaa": "0",
    "r_dynamic": "1",
    "r_scale": "1",
    "viewsize": "100",
    "gl_texturemode": "GL_LINEAR_MIPMAP_LINEAR",
    "scr_sbaralpha": "0.75",
    "r_shadows": "0",
    "r_particles": "1",
    "r_wateralpha": "1",
    "gl_texture_anisotropy": "1",
}
QOPTIONS = {
    "default": {},
    "nearest": {"gl_texturemode": "GL_NEAREST_MIPMAP_NEAREST"},
    "bilinear": {"gl_texturemode": "GL_LINEAR_MIPMAP_NEAREST"},
    "nodyn": {"r_dynamic": "0"},
    "nohud": {"viewsize": "120"},
    "opaquehud": {"scr_sbaralpha": "1"},
    "half": {"r_scale": "2"},
    "simple": {
        "gl_texturemode": "GL_LINEAR_MIPMAP_NEAREST",
        "r_dynamic": "0",
        "viewsize": "120",
    },
}
OBASE = {
    "com_introplayed": "1",
    "com_maxfps": "0",
    "r_fullscreen": "1",
    "r_mode": "-1",
    "r_colorbits": "24",
    "r_depthbits": "24",
    "r_stencilbits": "8",
    "r_displayRefresh": "60",
    "r_swapInterval": "0",
    "s_initsound": "0",
    "cl_motd": "0",
    "cl_allowDownload": "0",
    "net_enabled": "0",
    "com_hunkMegs": "192",
    "cl_renderer": "opengl1",
    "r_textureMode": "GL_LINEAR_MIPMAP_NEAREST",
    "r_picmip": "1",
    "r_fastsky": "0",
    "r_dynamiclight": "1",
    "cg_draw2D": "1",
    "ttycon": "0",
}
OOPTIONS = {
    "vertex": {"r_texturebits":"16", "r_vertexLight":"1"},
    "multi0": {"r_texturebits":"16", "r_ext_multitexture":"0"},
    "light": {"r_texturebits":"16", "r_lightmap":"1"},
    "bright": {"r_texturebits":"16", "r_fullbright":"1"},
    "auto": {"r_texturebits": "0"},
    "tex16": {"r_texturebits": "16"},
    "default": {},
    "nearest": {"r_textureMode": "GL_NEAREST_MIPMAP_NEAREST"},
    "trilinear": {"r_textureMode": "GL_LINEAR_MIPMAP_LINEAR"},
    "nodyn": {"r_dynamiclight": "0"},
    "nohud": {"cg_draw2D": "0"},
    "fastsky": {"r_fastsky": "1"},
    "tex0": {"r_picmip": "0"},
    "tex2": {"r_picmip": "2"},
    "simple": {"r_fastsky": "1", "r_dynamiclight": "0", "r_picmip": "2"},
}
DEMOS = {"oa": "demo088-test1", "fly": "flyby_compromise", "stress": "stress_bases3"}
DONE = re.compile(
    r"([0-9]+) frames[, ]+([0-9]+(?:\.[0-9]+)?) seconds[,: ]+([0-9]+(?:\.[0-9]+)?) fps",
    re.I,
)


def command(tmp, case, cfg):
    game, w, h, variant, runtime = case
    assert game in ("q", *DEMOS) and (w, h) in (
        (640, 480),
        (800, 600),
        (1024, 768),
        (1280, 720),
        (1600, 768),
    )
    assert re.fullmatch(r"[a-zA-Z0-9_-]+", runtime)
    root = D / ("pres" if runtime == "pres_copy" else runtime)
    if runtime == "installed":
        root = Path("/usr/lib/i386-linux-gnu")
    lib = list((root / "poulsback").glob("libgallium*.so"))
    assert len(lib) == 1 and (root / "libGLX_poulsback.so.0").is_file()
    env = dict(
        os.environ,
        HOME=tmp,
        XDG_CACHE_HOME=tmp,
        XDG_CONFIG_HOME=tmp,
        XDG_DATA_HOME=tmp,
        SDL_AUDIODRIVER="dummy",
        SDL_VIDEODRIVER="x11",
        vblank_mode="0",
        LD_LIBRARY_PATH=f"{root}:{root}/poulsback",
        LIBGL_DRIVERS_PATH=str(root / "dri"),
        __GLX_VENDOR_LIBRARY_NAME="poulsback",
    )
    for k in [
        "POULSBACK_METRICS",
        "POULSBACK_TRACE",
        "LD_PRELOAD",
        "PB_SWAP_LOG",
        "PB_READBACK",
    ]:
        env.pop(k, None)
    if runtime == "capacity":
        assert hashlib.sha256(lib[0].read_bytes()).hexdigest() == "f48d795b9b4f1dbf0ab6caeea79604762062e1bb2aa50b1d4f9a850bc8a3b8ca"
    if runtime == "installed":
        for key in [
            "LD_LIBRARY_PATH",
            "LIBGL_DRIVERS_PATH",
            "__GLX_VENDOR_LIBRARY_NAME",
        ]:
            env.pop(key, None)
        assert (
            hashlib.sha256(lib[0].read_bytes()).hexdigest()
            == "d42dc981df9df91946d681666ebb6e38779a07504fda0ead39514ce0d1382257"
        )
    env.pop("PB_TEX_INFO", None)
    env.pop("PB_TEST_COPY", None)
    if runtime == "pres_copy":
        env["PB_TEST_COPY"] = "1"
    if cfg["metrics"]:
        env["POULSBACK_METRICS"] = tmp + "/counts"
    wrap = [
        "bwrap",
        "--ro-bind",
        "/",
        "/",
        "--dev-bind",
        "/dev",
        "/dev",
        "--proc",
        "/proc",
        "--bind",
        tmp,
        tmp,
        "--unshare-net",
        "--die-with-parent",
    ]
    if cfg.get("swaps"):
        wrap += [
            "--setenv",
            "LD_PRELOAD",
            str(D / "swap.so"),
            "--setenv",
            "PB_SWAP_LOG",
            tmp + "/swaps",
        ]
        if cfg.get("textures"):
            assert game == "oa" and cfg["readback"]
            wrap += ["--setenv", "PB_TEX_INFO", "1"]
        if cfg.get("readback"):
            wrap += ["--setenv", "PB_READBACK", "1"]
        if cfg.get("profile"):
            wrap += ["--setenv", "PB_PROFILE_CPU", "1"]
    if game == "q":
        demo = cfg.get("quake_demo", "demo1")
        assert demo in ("demo1", "demo2", "demo3")
        profile = Path(tmp) / "profile"
        (profile / "id1").mkdir(parents=True)
        real = Path.home() / ".quakespasm"
        assert real.is_dir()
        wrap += ["--bind", str(profile), str(real)]
        opts = QBASE | QOPTIONS[variant]
        settings = "".join(f"{key} {value}\n" for key, value in opts.items())
        checks = "".join(key + "\n" for key in opts)
        (profile / "id1" / "autoexec.cfg").write_text(
            settings + "echo PB_BEGIN\n" + checks + f"timedemo {demo}\n"
        )
        args = [
            "/usr/games/quakespasm",
            "-basedir",
            "/usr/share/games/quake",
            "-fullscreen",
            "-width",
            str(w),
            "-height",
            str(h),
            "-nosound",
            "-noextmusic",
            "-nocdaudio",
            "-nojoy",
            "-nomouse",
        ]
        process = "quakespasm"
    else:
        opts = (
            OBASE
            | OOPTIONS[variant]
            | dict(fs_homepath=tmp + "/oa", r_customwidth=str(w), r_customheight=str(h))
        )
        args = ["/usr/games/openarena"]
        profile = Path(opts["fs_homepath"]) / "baseoa"
        profile.mkdir(parents=True)
        (profile / "autoexec.cfg").write_text(
            "".join(f'set {k} "{v}"\n' for k, v in opts.items() if k != "fs_homepath")
            + "echo PB_PROFILE\n"
        )
        for k in [
            "fs_homepath",
            "com_introplayed",
            "net_enabled",
            "cl_renderer",
            "r_mode",
            "r_fullscreen",
            "r_customwidth",
            "r_customheight",
            "r_swapInterval",
            "s_initsound",
            "com_hunkMegs",
        ]:
            args += ["+set", k, opts[k]]
        if "r_texturebits" in opts:
            args += ["+set", "r_texturebits", opts["r_texturebits"]]
        for k in ("r_vertexLight","r_ext_multitexture","r_lightmap","r_fullbright"):
            if k in opts:
                args += ["+set", k, opts[k]]
        if cfg.get("cvars"):
            (profile / "pbcheck.cfg").write_text(
                "echo PB_VARS\n"
                + "".join(k + "\n" for k in (OBASE | OOPTIONS[variant]))
                + "echo PB_ENDVARS\n"
            )
            args += ["+exec", "pbcheck.cfg"]
        args += [
            "+set",
            "timedemo",
            "1",
            "+set",
            "nextdemo",
            "quit",
            "+echo",
            "PB_BEGIN",
            "+demo",
            DEMOS[game],
        ]
        process = "ioquake3"
    return wrap + ["--", "stdbuf", "-oL", "-eL"] + args, env, process, lib[0]


def child(pid, name):
    try:
        if (Path("/proc") / str(pid) / "comm").read_text().strip() == name:
            return pid
        children = Path(f"/proc/{pid}/task/{pid}/children").read_text().split()
    except OSError:
        return None
    for kid in children:
        c = child(int(kid), name)
        if c:
            return c
    return None


def cpu(pid):
    t = Path(f"/proc/{pid}/stat").read_text().split()
    return (int(t[13]) + int(t[14])) * 1000 / os.sysconf("SC_CLK_TCK")


def end_game(p, pid):
    if p.poll() is not None:
        return
    if pid:
        try:
            os.kill(pid, signal.SIGINT)
        except ProcessLookupError:
            pass
        try:
            p.wait(6)
            return
        except sp.TimeoutExpired:
            pass
    try:
        os.killpg(p.pid, signal.SIGTERM)
    except ProcessLookupError:
        pass
    try:
        p.wait(4)
    except sp.TimeoutExpired:
        os.killpg(p.pid, signal.SIGKILL)
        p.wait(5)


def diag(tmp, samples, events, cpus, cfg):
    result = {}
    paths = list(Path(tmp).glob("counts.*"))
    if paths:
        rows = [
            json.loads(line)
            for line in paths[0].read_text().splitlines(keepends=True)
            if line.endswith("\n")
        ]
        skip = [
            "skipped_maps",
            "skipped_draws",
            "skipped_clears",
            "skipped_blits",
            "programs_refused",
            "context_stops",
        ]
        result["skips"] = {k: max((r.get(k, 0) for r in rows), default=0) for k in skip}
        series = {
            r["frame"]: r
            for r in rows
            if r["frame"] and not r.get("final") and r["frame"] % 100 == 0
        }
        result["metric_frames"] = sorted(series.keys())
        if len(series) > 2:
            start = 200
            end = min(max(series), 900)
            a, b = series[start], series[end]
            count = end - start
            t0, t1 = a["t_us"] * 1000, b["t_us"] * 1000
            ms = (t1 - t0) / count / 1e6
            result["window"] = [start, end, round(ms, 5)]
            result["metrics"] = {
                k: b[k] - a[k]
                for k in b
                if k in a
                and k
                not in (
                    "t_us",
                    "pid",
                    "frame",
                    "final",
                    "frame_window_worst_us",
                    "frame_gap_p99_us",
                    "frame_worst_gap_us",
                )
                and isinstance(b[k], int)
                and b[k] != a[k]
            }
            result["gpu"] = lab.stats(samples, events, dict(t0=t0, t1=t1, ms=ms))
            snap = [v for v in cpus if t0 <= v[0] <= t1]
            if len(snap) > 1:
                duration = (snap[-1][0] - snap[0][0]) / 1e6
                result["process_ms"] = [
                    round((snap[-1][j] - snap[0][j]) / duration * ms, 3) for j in [1, 2]
                ]
            vb = [t for k, t in events.values() if k == "vblank" and t0 <= t <= t1]
            if len(vb) > 2 and not result["gpu"].get("missing"):
                result["hz"] = round(1e9 * (len(vb) - 1) / (max(vb) - min(vb)), 4)
    path = Path(tmp) / "swaps"
    if path.is_file():
        lines = [line.split() for line in path.read_text().splitlines()]
        if cfg.get("textures"):
            result["textures"] = [[int(x) for x in r[1:]] for r in lines if r[0] == "T"]
        result["profile_errors"] = [" ".join(r[1:]) for r in lines if r[0] == "E"]
        result["profile_counts"] = [
            [int(x) for x in r[1:]] for r in lines if r[0] == "P"
        ]
        result["histogram"] = {
            r[1]: int(r[2]) for r in lines if r[0] == "H" and len(r) == 3
        }
        result["image"] = [r[1:] for r in lines if r[0] == "C" and len(r) == 9]
        seq = [(int(r[2]), int(r[3])) for r in lines if r[0] == "S" and len(r) == 4]
        result["swaps"] = len(seq)
        if len(seq) >= 900:
            result["window_ns"] = seq[899][0] - seq[199][0]
        result["gaps_us"] = [round((b[0] - a[0]) / 1000) for a, b in zip(seq, seq[1:])][
            :1000
        ]
        result["swap_us"] = [round((b - a) / 1000) for a, b in seq[:1000]]
    return result


def trial(tmp, case, cfg):
    game, w, h, variant, runtime = case
    lab.setmode(f"{w}x{h}")
    lab.check()
    lab.health()
    assert lab.out(*lab.xf) == "false"
    args, env, name, lib = command(tmp, case, cfg)
    samples = []
    events = {}
    cpus = []
    pid = None
    loaded = False
    last_mode = None
    temps = [lab.temp()]
    xp = int(lab.out("pgrep", "-x", "Xorg").split()[0])
    stop = cfg.get("stop", 0) if game != "q" else 0
    if stop:
        assert cfg["swaps"] and stop in (500, 700, 900)
    reached = False
    start = time.monotonic()
    reason = None
    show = time.monotonic() + 2.2
    with tempfile.TemporaryFile(dir=tmp) as out:
        p = sp.Popen(
            args,
            cwd=tmp,
            env=env,
            stdin=sp.DEVNULL,
            stdout=out,
            stderr=sp.STDOUT,
            start_new_session=True,
        )
        try:
            while p.poll() is None:
                lab.check()
                temps.append(lab.temp())
                if temps[-1] >= 72000:
                    reason = "heat"
                    break
                if time.monotonic() - start > cfg.get("timeout", 180):
                    reason = "timeout"
                    break
                if not pid:
                    pid = child(p.pid, name)
                if pid and not loaded:
                    try:
                        loaded = str(lib) in Path(f"/proc/{pid}/maps").read_text()
                    except FileNotFoundError:
                        pass
                if loaded and not last_mode and time.monotonic() > show:
                    last_mode = lab.mode()
                if cfg["debug"]:
                    samples.append(lab.sample(events))
                    if pid:
                        try:
                            cpus.append((time.monotonic_ns(), cpu(pid), cpu(xp)))
                        except OSError:
                            pass
                data = os.pread(
                    out.fileno(), 8192, max(0, os.fstat(out.fileno()).st_size - 8192)
                ).decode("latin1")
                if DONE.search(data):
                    break
                if stop and Path(tmp + "/swaps").exists():
                    with open(tmp + "/swaps", "rb") as f:
                        f.seek(max(0, os.fstat(f.fileno()).st_size - 180))
                        if any(
                            s.startswith(b"S ") and int(s.split()[1]) >= stop + 2
                            for s in f.read().splitlines(keepends=True)
                            if s.endswith(b"\n") and len(s.split()) == 4
                        ):
                            reached = True
                            break
                try:
                    p.wait(0.20 if cfg["debug"] else 0.32)
                except sp.TimeoutExpired:
                    pass
        finally:
            end_game(p, pid)
        size = os.fstat(out.fileno()).st_size
        output = os.pread(out.fileno(), min(size, 2000000), 0).decode("latin1")
        if size > 2000000:
            output += os.pread(out.fileno(), 32000, size - 32000).decode("latin1")
    lab.health()
    if reason == "heat":
        lab.emit("interrupted", case=case, reason=reason, temp=max(temps))
        return False
    matches = DONE.findall(output)
    details = diag(tmp, samples, events, cpus, cfg)
    if runtime in ("pres", "pres_copy"):
        details["present"] = lab.present(output)
    if cfg.get("cvars"):
        keys = QBASE if game == "q" else OBASE | OOPTIONS[variant]
        found = {}
        for s in output.splitlines():
            line = re.sub(r"\^[0-9]|\x1b\[[0-9;]*m", "", s.strip())
            m = re.match(r'^"([^"]+)" is:?\s*"([^"]*)"', line, re.I)
            if m:
                for k in keys:
                    if m[1].lower() == k.lower() and re.fullmatch(
                        "[a-zA-Z0-9_.-]{1,60}", m[2]
                    ):
                        found[k] = m[2]
        details["cvars"] = found
        if cfg.get("probe_cvars"):
            details["probe_lines"] = [
                s[:120]
                for s in output.splitlines()
                if any(s.lower().startswith('"' + k.lower() + '"') for k in keys)
            ][:24]
    if cfg["metrics"]:
        assert details.get("window", [])[:2] == [200, 900] and details.get("metrics")
    if cfg.get("job_sites"):
        assert cfg.get("metrics") and runtime == "capacity"
        caprows = []
        counts = Counter()
        draws = Counter()
        order = Counter()
        frame = 0
        pending = []
        for line in output.splitlines():
            if line.startswith("PB_SWAP "):
                frame += 1
                assert int(line.split()[1]) == frame
                if 200 < frame <= 900:
                    order[tuple(pending)] += 1
                pending.clear()
            if 200 <= frame < 900 and line.startswith("PB_LIMIT "):
                row = list(map(int,line.split()[1:]))
                assert len(row) == 10
                caprows.append([frame, *row])
            if line.startswith("PB_JOB ") and 200 <= frame < 900:
                _, kind, caller, loc, n, swap, loaded, zfree, bw, bh = line.split()
                assert kind in ("split","flush") and re.fullmatch("[a-zA-Z0-9_]+",caller)
                key = (kind,caller,int(loc),int(swap),int(loaded),int(zfree),int(bw),int(bh))
                counts[key] += 1
                draws[key] += int(n)
                pending.append((kind,caller,int(loc)))
        assert frame >= 900 and counts and sum(order.values()) == 700
        details["limits"] = caprows
        details["jobs"] = [[n, draws[k], *k] for k,n in counts.most_common()]
        details["sequences"] = [[n, list(k)] for k,n in order.most_common()]
    if cfg.get("shaders"):
        hist = [s.split() for s in output.splitlines() if s.startswith("PB_HIST ")]
        shapes = [
            list(map(int, s.split()[1:]))
            for s in output.splitlines()
            if s.startswith("PB_ROW ")
        ]
        assert (
            len(hist) == 1
            and hist[0][2] == "0"
            and len(shapes) == int(hist[0][1])
            and shapes
        )
        details["shapes"] = shapes
        assert sum(r[0] for r in shapes) == details["metrics"]["draws_gpu"]
        assert sum(r[1] for r in shapes) == details["metrics"]["vertices_gpu"]
    if cfg.get("rects"):
        assert cfg["shaders"]
        cuts = Counter()
        frame = 0
        for line in output.splitlines():
            if line.startswith("PB_FRAME "):
                frame += 1
                assert int(line.split()[1]) == frame
            if 200 <= frame < 900 and line.startswith("PB_RECT "):
                key = tuple(map(int, line.split()[1:]))
                assert len(key) == 13
                cuts[key] += 1
        assert frame >= 900
        for name, k in [("mask_changes", 2), ("mask_objects", 3), ("mask_pixels", 4)]:
            assert sum(x[k] * freq for x, freq in cuts.items()) == details[
                "metrics"
            ].get(name, 0)
        details["rects"] = [[n, *key] for key, n in cuts.most_common()]
        details["sops"] = [
            s.split()[1:] for s in output.splitlines() if s.startswith("PB_SOP ")
        ]
        assert sum(int(s[1]) for s in details["sops"]) == sum(
            s[0] for s in shapes if s[7:] == [16, 16]
        )
    info = [
        s.strip()[:150]
        for s in output.splitlines()
        if re.search(
            "GL_RENDERER|^MODE:|^Video mode |^Playing demo|^PB_BEGIN|^PB_PROFILE|^Demo file:|^.*[0-9] frames[, ]+[0-9.]+ seconds|refused|skipped draw|context stopped|Unknown command|not supported in|^ERROR:|couldn't load",
            s,
            re.I,
        )
    ][:20]
    bad = re.search(
        "poulsback: refused|skipped draw|context stopped|Unknown command|couldn.t load demo",
        output,
        re.I,
    )
    if (
        stop
        and reached
        and "PB_BEGIN" in output
        and "PB_PROFILE" in output
        and "Demo file: demos/" + DEMOS[game] in output
    ):
        gaps = details["gaps_us"][199 : stop - 1]
        assert len(gaps) == stop - 200
        n = stop - 200
        seconds = (details["window_ns"] / 1e9) if stop == 900 else sum(gaps) / 1000000
        matches = [(n, seconds, n / seconds)]
        details["swap_interval"] = [200, stop]
    valid = bool(
        matches
        and (not stop or reached)
        and loaded
        and "SGX535" in output
        and not reason
        and not bad
        and last_mode == f"{w}x{h}"
        and not any(details.get("skips", {}).values())
    )
    if game == "q" and (
        f"Playing demo from {cfg.get('quake_demo', 'demo1')}.dem" not in output
        or "PB_BEGIN" not in output
    ):
        valid = False
    if cfg.get("swaps") and not details.get("window_ns") and stop not in (500, 700):
        valid = False
    if cfg.get("readback") and len(details.get("image", [])) < 3:
        valid = False
    if not valid:
        lab.emit(
            "invalid",
            case=case,
            rc=p.returncode,
            reason=reason,
            loaded=loaded,
            mode=last_mode,
            info=info,
            temp=max(temps),
            tail=output[-700:],
            keys=list(details),
            skips=details.get("skips"),
        )
        if cfg.get("pilot"):
            return True
        raise RuntimeError("invalid timedemo")
    frames, seconds, fps = matches[0]
    lab.emit(
        "result",
        case=case,
        mode=last_mode,
        temp=[temps[0], max(temps), lab.temp()],
        loaded=loaded,
        renderer="SGX535",
        frames=int(frames),
        seconds=float(seconds),
        fps=float(fps),
        rc=p.returncode,
        info=info,
        **details,
    )
    return True


def main():
    if not __debug__:
        raise RuntimeError("Assertions must be enabled")
    cfg = json.load(sys.stdin)
    lab.until = cfg["deadline"]
    lock = open(D / "lab.lock", "a")
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    native = lab.mode()
    old = lab.out(*lab.xf)
    dbg = lab.out("sudo", "-n", "cat", lab.debug)
    if cfg.get("profile"):
        assert cfg.get("swaps") and not cfg.get("readback")
    if cfg.get("shaders"):
        assert cfg["metrics"] and cfg.get("swaps")
    assert (
        native == "1600x768"
        and old == "true"
        and dbg == "0"
        and cfg["debug"] in [0, 80]
    )
    lab.check()
    lab.health()
    for sig in (signal.SIGHUP, signal.SIGTERM):
        signal.signal(sig, lambda s, f: sys.exit(1))
    lab.emit(
        "begin",
        config=cfg,
        kernel=os.uname().release,
        exe=hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        temp=lab.temp(),
    )
    try:
        sp.check_call(lab.xf + ["-s", "false"])
        time.sleep(0.7)
        if cfg["debug"]:
            lab.setdebug(cfg["debug"])
        for case in cfg["cases"]:
            for attempt in range(3):
                lab.cool()
                until_cold = time.monotonic() + 420
                while lab.temp() > cfg.get("start_temp", 65500):
                    assert time.monotonic() < until_cold
                    lab.check()
                    time.sleep(5)
                with tempfile.TemporaryDirectory(dir=D) as tmp:
                    if trial(tmp, case, cfg):
                        break
            else:
                raise RuntimeError("repeated heat limit")
    finally:
        try:
            if cfg["debug"]:
                lab.setdebug(dbg)
        finally:
            try:
                lab.setmode(native)
            finally:
                sp.check_call(lab.xf + ["-s", old])
        lab.emit(
            "restored",
            mode=lab.mode(),
            xf=lab.out(*lab.xf),
            debug=lab.out("sudo", "-n", "cat", lab.debug),
            temp=lab.temp(),
        )


if __name__ == "__main__":
    main()
