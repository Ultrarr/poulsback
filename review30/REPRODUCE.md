# Reproducing the SGX535 branch review

## Offline audit

Run `python3 -IB verify.py` from this directory with Python 3.10 or later. No network, drivers or dependencies are required. Individual datasets can also be selected, e.g. `python3 -IB verify.py texture controls`. The verifier checks run order, library identities across runs, restored display settings, RGB hashes, RGBA8 tile samples, and timing calculations. The JSONL files retain individual intervals in nanoseconds. Use the verifier's nearest-rank p99. The live runner's quick p99 field selects the next slower value for 700 intervals.

[trees.json](trees.json) gives the commits and Git trees. Apply one [patch](patches) per fresh worktree based on `4aa9a07604a1c199431a15ae4dcced279dc6e21c` of ishad0w/poulsback. Example in a clean driver checkout, with `review` pointing to this directory outside the checkout:

```sh
git apply --index "$review/patches/packed.patch"
git write-tree
```

Compare the result with the corresponding tree in the manifest. The combined compiler test applies blend then rgb in one checkout. All six trees were reconstructed from the archived patches and checked. The measured single compiler builds precede their final fixture additions (blend `aa0fdb1`, rgb `21be69f`). Only tests and a comment differ. The packed build includes the corrected deleted-storage accounting. The sibling `pages` branch is a comparison only. Its sources are outside these five patches. Use `--without-pages` on the game plans to reproduce the five-branch comparison independently.

## Build and test

Run the project's `make check-project check-gallium JOBS=4 CPU_TIME_SCALE=6` with the repository's pinned inputs in a Linux i386 build environment. Also run `make check-userspace JOBS=4 CPU_TIME_SCALE=3` on each compiler change. The project formatting check covers changed C and header files. [checks.txt](checks.txt) records the final results. Both initial compiler Gallium runs hit 30-second timeouts on a busy host. Both complete reruns passed with the larger allowance. This scope excludes the full kernel and release suites.

For hardware tests use the offline [build script](../src/build.sh) with the matching i386 container, the project's verified Mesa inputs and a new output directory for each source tree. Put each resulting `mesa/` directory under its short name in a separate lab directory, e.g. `main/poulsback/libgallium*.so`, `main/dri/` and `main/libGLX_poulsback.so.0`. Keep the system driver installed.

In the empty lab directory alongside these per-process builds:

```sh
cp "$review"/../src/{run.py,check.c,fill2.c,swap.c,profile.h} .
cp "$review"/../cycle02/games.py mem47d.py
cp "$review"/../cycle03/stream_rgb.py "$review"/dynbench.py .
patch -p1 < "$review/runners.patch"
sed 's/"grid",/"sparse",/' run.py > sparse-run.py
python3 -IB "$review/grid.py" fill2.c
python3 -IB "$review/sparse.py"
mkdir -p sgx535-lab/code
cp check.c sgx535-lab/code/
cp "$review/fill2-original.c" sgx535-lab/code/fill2.c
for p in check fill2; do
    gcc -O2 -Wall -Wextra -Werror -o "$p" "sgx535-lab/code/$p.c" -lGL -lX11 -lm
done
for p in grid sparse; do
    gcc -O2 -Wall -Wextra -Werror -o "$p" "$p.c" -lGL -lX11 -lm
done
gcc -O2 -fPIC -shared -o swap.so swap.c -ldl -lGL
```

Use Bash and a 32-bit GL/X11 toolchain. The two original probes embed source paths and line numbers through assertions. The timing probe uses [the source before formatting](fill2-original.c). The geometry generators use the formatted copy in src. Rebuilding with Debian i386 GCC 12.2.0-14+deb12u1 reproduced the SHA-256 of all four probes and swap.so.

The dedicated VAIO X11 desktop needs AC, 1600×768, the XFCE compositor initially on, access to driver health and temperature readings, and sole use of the GPU. The runners temporarily turn compositing off and restore it on exit. Keep tests serialized with other workloads sharing the device. Hardware replay requires the local games, demos and QA capture. No game data, images or traces are included.

## Hardware plans

`plan.py` reads the header of an existing log, refreshes the deadline and computes the hashes of the local builds. Inspect the generated JSON before redirecting it to the appropriate runner on the lab machine. Save output to a fresh file. For example:

```sh
python3 -IB "$review/plan.py" "$review/texture.jsonl" --without-pages > texture.plan
python3 -B dynbench.py < texture.plan > new-texture.jsonl
```

| Source logs | Runner | Conditions |
|---|---|---|
| `*-pixels`, blend-speed, rgb-speed, `grid-*` | `python3 -B run.py` | GLX SGX535, 256×256 RGBA8 or 1600×768 X11 |
| `sparse-*` | `python3 -B sparse-run.py` | As above, restricted executable list includes sparse |
| texture, controls, doom | `python3 -B dynbench.py` | OpenArena demo088-test1, QuakeSpasm demo1, GLBoom+ Freedoom 2 demo1, offline |
| frames | `python3 -B stream_rgb.py "$qa"` | Existing private `/var/tmp/pb-qa.*` directory containing usr/bin/glretrace and fullframes.trace |

The replay iterates over the four library entries once. It ignores the timing plan's cases. SHA-256 of the trace was `80ac68067a4573d76e9e7c9f05c10b1b1971ace660d84b2516b792e0318be13a`. Hardware logs identify the executable and library hashes. The swap probe used in the game trials had SHA-256 `ebfeefe88b7206b0a7f58ed290fa021cd99ac6ffee653be9ee0208478f8130e2`. Rebuilt binaries can differ. The recorded logs remain the inputs to the offline audit.
