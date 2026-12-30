# SPDX-License-Identifier: MIT
"""Submit a real Mako notification and wait for Sway to handle the committed buffer."""
import ctypes as c
import os
from pathlib import Path
import re
import subprocess as sp
import time


def banners(use, child, pulse, count):
    log = Path("mako.log")
    out = use(log.open("wb"))
    p = use(child(["mako", "--default-timeout", "3000"], stdout=sp.DEVNULL, stderr=out,
                  env=dict(os.environ, WAYLAND_DEBUG="client")))
    sp.check_call(["gdbus", "wait", "--session", "--timeout", "8",
                   "org.freedesktop.Notifications"])
    assert p.poll() is None
    ptr, string = c.c_void_p, c.c_char_p
    notify = c.CDLL("libnotify.so.4")
    notify.notify_init.argtypes = [string]
    notify.notify_notification_new.argtypes = [string, string, string]
    notify.notify_notification_new.restype = ptr
    notify.notify_notification_show.argtypes = [ptr, ptr]
    notify.notify_notification_close.argtypes = [ptr, ptr]
    notify.g_object_unref.argtypes = [ptr]
    assert notify.notify_init(b"Desktop test")
    result = {"mapped": [], "next": []}
    with log.open("rb") as trace:
        for i in range(-2, count):
            msg = notify.notify_notification_new(b"Update complete", b"All files are current", None)
            trace.seek(0, 2)
            begin = time.monotonic_ns()
            assert msg and notify.notify_notification_show(msg, None)
            lines = b""
            deadline = time.monotonic() + 1.5
            while True:
                lines += trace.read()
                m = re.search(rb"wl_surface@(\d+)\.attach\(wl_buffer@(\d+)", lines)
                if m and b"wl_buffer@" + m[2] + b".release(" in lines[m.end():]:
                    break
                if time.monotonic() > deadline:
                    raise RuntimeError(lines[-970:])
                time.sleep(.001)
            ready = time.monotonic_ns()
            after = pulse()
            if i >= 0:
                result["mapped"].append((ready-begin)//1000)
                result["next"].append((after-begin)//1000)
            time.sleep(.115)
            assert notify.notify_notification_close(msg, None)
            notify.g_object_unref(msg)
            time.sleep(.115)
            assert p.poll() is None
    return result
