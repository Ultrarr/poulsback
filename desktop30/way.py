# SPDX-License-Identifier: MIT
"""Sway on an isolated output. Launch only from desk.py on a private D-Bus bus."""
import contextlib
import json
import os
from pathlib import Path
import socket
import struct
import subprocess as sp
import sys
import time

D = Path(__file__).resolve().parent
sys.path.insert(0, str(D))
from desk import digest, gallium

CONFIG = """xwayland disable
output * mode 1600x768@60Hz
default_border pixel 2
focus_follows_mouse no
for_window [app_id="pb-marker"] floating enable, border none, move position 4 4
for_window [app_id="pb-test"] floating enable, resize set width 960 px height 540 px, move position 160 90
"""


def request(kind, msg=""):
    payload = msg.encode("ascii")
    sock.sendall(struct.pack("<6sII", b"i3-ipc", len(payload), kind) + payload)
    magic, length, reply = struct.unpack("<6sII", stream.read(14))
    assert magic == b"i3-ipc" and reply == kind
    return json.loads(stream.read(length))


def command(cmd):
    result = request(0, cmd)
    assert result and all(item["success"] for item in result), result


def pulse():
    marker.stdin.write(b".")
    marker.stdin.flush()
    line = marker.stdout.readline()
    assert line, marker.poll()
    return int(line)


def nodes(tree):
    yield tree
    for child in tree["nodes"] + tree["floating_nodes"]:
        yield from nodes(child)


def window():
    return next((v for v in nodes(request(4)) if v.get("app_id") == "pb-test"), None)


def motion(n, alpha):
    command('[app_id="pb-test"] opacity set ' + str(alpha))
    pos = []
    ts = [pulse()]
    for i in range(n+24):
        t = abs(i%96-48)
        x, y = 144+8*t, 78+2*t
        command(f'[app_id="pb-test"] move position {x} px {y} px')
        ts.append(pulse())
        if i in (12, 40, n+23):
            r = window()["rect"]
            pos.append([r["x"], r["y"]])
            assert abs(r["x"]-x) <= 3 and abs(r["y"]-y) <= 3, (r,x,y)
    assert len({tuple(v) for v in pos}) >= 2
    assert (r["width"], r["height"]) == (960,540), r
    intervals = [round((b-a)/1000) for a,b in zip(ts[24:], ts[25:])]
    assert len(intervals) == n and min(intervals) > 0
    return intervals


@contextlib.contextmanager
def child(args, **kwargs):
    p = sp.Popen(args, **kwargs)
    try:
        yield p
    finally:
        if p.poll() is None:
            p.terminate()
            try:
                p.wait(timeout=3)
            except sp.TimeoutExpired:
                p.kill()
                p.wait()


def main(root, n):
    global sock, stream, marker
    os.environ.update(WLR_BACKENDS="headless", WLR_HEADLESS_OUTPUTS="1",
                      WLR_RENDERER="gles2", WLR_RENDER_DRM_DEVICE="/dev/dri/renderD128",
                      WLR_NO_HARDWARE_CURSORS="1")
    for name in ("WAYLAND_DISPLAY", "SWAYSOCK", "I3SOCK", "DISPLAY"):
        os.environ.pop(name, None)
    config = Path.cwd() / "config"
    config.write_text(CONFIG)
    with contextlib.ExitStack() as stack:
        use = stack.enter_context
        sway = use(child(["sway", "-c", str(config)], stdout=sp.DEVNULL))
        for _ in range(120):
            assert sway.poll() is None, sway.poll()
            ipc = next(Path.cwd().glob("sway-ipc.*.sock"), None)
            way = next((x for x in Path.cwd().glob("wayland-*") if x.is_socket()), None)
            if ipc and way:
                break
            time.sleep(0.06)
        assert ipc and way and gallium(sway.pid, root)
        os.environ.update(WAYLAND_DISPLAY=way.name, SWAYSOCK=str(ipc))
        sock = use(socket.socket(socket.AF_UNIX, socket.SOCK_STREAM))
        sock.settimeout(5)
        sock.connect(str(ipc))
        stream = use(sock.makefile("rb"))
        out, = request(3)
        assert out["active"] and out["rect"]["width"] == 1600 and out["rect"]["height"] == 768, out
        marker = use(child([D / "marker"], stdin=sp.PIPE, stdout=sp.PIPE))
        pulse()
        script = 'i=0; while [ $i -lt 30 ]; do printf "\\033[36m%02d\\033[0m   Desktop test      [==========================]     Complete\\n" "$i"; i=$((i+1)); done;exec sleep 50'
        foot = use(child(["foot", "--app-id=pb-test", "--title=Desktop test", "sh", "-c", script],
                         stdout=sp.DEVNULL))
        for _ in range(150):
            assert foot.poll() is None, foot.poll()
            if window():
                break
            time.sleep(0.05)
        time.sleep(0.5)
        for _ in range(8):
            command('[app_id="pb-test"] resize set width 960 px height 540 px')
            time.sleep(.22)
            geom = window()["rect"]
            if (geom["width"], geom["height"]) == (960,540):
                break
        assert (geom["width"], geom["height"]) == (960,540), geom
        if len(sys.argv) == 4 and sys.argv[3] == "mako":
            from banner import banners
            result = banners(use, child, pulse, n)
            assert foot.poll() is None and gallium(sway.pid, root)
            print(json.dumps(result))
            return
        result = dict(marker=digest(D / "marker"), mode=out["current_mode"],
                      size=[geom["width"],geom["height"]],
                      opaque=motion(n,1), translucent=motion(n,0.78))
        assert foot.poll() is None and gallium(sway.pid, root)
        print(json.dumps(result))


if __name__ == "__main__":
    main(Path(sys.argv[1]), int(sys.argv[2]))
