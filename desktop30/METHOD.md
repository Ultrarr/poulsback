# Reproducing the desktop comparison

Use the i386 toolchain and a dedicated VAIO P with a running 1600×768 XFCE session. Xorg, the kernel module and Xfwm4 stay in place. These tests temporarily display their own windows. Run them on an idle test machine. The host builds used the two source trees in [README](README.md), the same locked inputs and the repository release script `packaging/tools/build-mesa.sh` including its profile collection and link-time optimisation. Each tree had its own output and profile directory. Extract the Mesa runtime layout from each build into `deskA` and `deskB`. Both directories should contain `poulsback/`, `dri/`, `gbm/`, `egl_vendor.d/`, libEGL and libGLX. Compare libgallium hashes against the first lines of the logs. Source hashes and programme versions matter even if rebuilding with a different profile changes the library hash.

Build these probes for i386 alongside [check.c](../src/check.c). Use the stable xdg-shell XML from the Wayland protocols staged for Mesa. The generated headers and protocol implementation are build products.

```sh
wayland-scanner client-header xdg-shell.xml xdg-shell.h
wayland-scanner private-code xdg-shell.xml xdg-shell.c
gcc -O2 -Wall -Wextra -Wno-unused-parameter -Werror -o marker marker.c xdg-shell.c -lwayland-client
for tool in ui back check
do
    gcc -O2 -Wall -Wextra -Werror -o "$tool" "$tool.c" -lGL -lX11 -lm -ldl
done
```

Copy the probes, the Python scripts and [run.py](../src/run.py) to the same private staging directory. The lab provides read access to the kernel debug and engine state files via non-interactive `sudo cat`, and exposes the AC and thermal sensors used by run.py. The optional local guard checks for competing benchmarks before taking measurements. Reserve the device using the same external lock as the other jobs on the machine. Each command below ran separately with both lab locks held for its entire duration. There is no need to disable the desktop compositor.

```sh
ulimit -c 0
python3 -IB pixels.py > pixels.jsonl
for scene in gl notify way back mako
do
    python3 -IB desk.py bench "$scene" > "$scene.jsonl" || exit 1
done
python3 -IB verify.py
```

The driver directories are selected for the test processes only. The GLX process and Sway must map libgallium from the requested directory. Each trial has a fresh temporary home and shader cache. The notification daemons and the headless compositor use private D-Bus sessions. Display mode, AC power, composition, engine state and temperature are checked. Trials start at or below 62 °C and abort at 72 °C. Kernel debugging is off.

## What each timer includes

- `move` sends XMoveWindow to a managed window, waits for a structure event and verifies a new root-relative position. The client draws once before the series. This measures window-manager response. Multiple moves may be combined for one physical frame.
- `redraw` scrolls a list and updates progress bars. `drag` also moves that window. `toast` adds a sliding translucent notification inside the same application. The total ends after glFinish, glXSwapBuffers and XSync. The `_gl` subinterval ends at glFinish and can include back pressure from earlier frames. Swap interval zero does not uncap the compositor. The hash covers the application's own RGBA back buffer at two fixed points outside timing.
- `back` and `back_toast` repeat those GL commands with glFinish on each step and no timed buffer swaps. These figures estimate work in the rendering path. They cannot be interpreted as display FPS.
- `notify` calls libnotify and waits for MapNotify from the private xfce4-notifyd, checking the window PID. The timer includes the D-Bus call and PID check. The probe waits for unmap before throwing away a notification. GTK startup, the first two notifications, dwell time and dismissal are outside the sample.
- `opaque` and `translucent` move a real Foot terminal through Sway's IPC at opacity 1.0 and 0.78. A separate 80×60 Wayland surface in the corner damages one pixel after each command. Intervals are measured between client receipts of wl_surface.frame on that marker. The test checks window geometry and samples positions. It includes Python, IPC and compositor scheduling. The virtual output provides no timing for physical scanout.
- `mapped` and `next` use real Mako notifications over Foot on the private Sway output. Only Mako emits a Wayland trace to a temporary file. The first timer ends on observing release of the attached shared-memory buffer, polled every millisecond. The second ends on the subsequent marker callback. Both begin at the libnotify call. Buffer release does not guarantee presentation. The trace and polling add overhead.

The logs contain microseconds for individual samples. Each scene alternates A/B order in balanced pairs. Statistics use the median of per-run arithmetic means per version, pooled nearest-rank p95, and the number of pairs where B has a lower mean. A negative time delta favours B. Pairs are independent of the number of samples in a run. The 25 ms threshold is a descriptive tail count. No metric here is physical input-to-photon latency.
