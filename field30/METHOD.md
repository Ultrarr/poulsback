# How to check the comparisons

Run `python3 -IB verify.py` here. Only the Python standard library and the two results directories are required. The script checks the build hashes against the [previous measurements](../review30/), per-build order, timing arithmetic, available counters and the two readback fingerprints for each generated 2D scene. It prints individual series and the combined eight-pair GLtron comparison. Use the median of per-run FPS for each build. Pairwise wins and ranges compare runs made in the same block. Percentages use unrounded speeds.

For the 2D probe, follow [the i386 lab setup](../review30/REPRODUCE.md) on an idle VAIO with the same GLX environment. Put `canvas.c` and `canvas-plan.py` in the lab directory. The plan uses the local lab's `guard.idle()` preflight for exclusive use. Start from the run.py with grid support. Keep all device locks for the duration of the test, as for the previous experiments.

```sh
gcc -O2 -Wall -Wextra -Werror -o canvas canvas.c -lGL -lX11 -lm
sed 's/"grid",/"canvas",/' run.py > canvas-run.py
python3 -B canvas-plan.py > canvas.plan
python3 -B canvas-run.py < canvas.plan > new-canvas.jsonl
```

For the full-screen QuakeSpasm demo1 test, the [previous runner](../review30/dynbench.py) reads the plan in the first record of qbox.jsonl. Refresh it with [plan.py](../review30/plan.py). Its FPS are based on 350 intervals after swap 200. This is the only game in this comparison timed with that swap probe.

The remaining games use local, private game kits. The game assets, captures, DLLs, launchers and Wine prefix are excluded from this report. The [wrapper](games.py) calls the existing suite's verify and trial functions in private working directories with no network access for the game. The archived wrapper includes the stricter cooldown and CPU-idle gate used for the final SDL2 and CityIntro passes. Earlier native GL runs used a 64.5 °C start gate. The kit checks SGX health, driver debug state, loaded Mesa and the GPU counters before accepting a run. Windows tests additionally require the expected DLLs, D3D9 swapchain, the Sarek Legacy device log, and hardware SGX535. The guest can report a simulated D3D adapter name. The host GL renderer is the relevant identifier.

- The shared kit was updated during the first SDL2 series. The incomplete sequence was discarded. Both games were restarted using verified local copies of the original packages. The wrapper uses four builds for `edgar` and `blob`, as for `pipe`. The launcher also checks the SDL2 direct3d marker from frame 40. It selects the next multiple-of-100 driver counter, then measures the next 200 frames. The scene marker and driver counter refer to different stages.
- For Wine, create a fresh owner-only directory under the per-run output and use a private bwrap bind over `/run/user/<uid>/wine` in the sandbox before launching. The two attempts in field.jsonl preceding GLtron failed before Wine could create a socket. They carry no timings. wine.jsonl covers the hardware retry. [city.py](city.py) checks the same FTE demos on box before running Unreal Tournament. The scripts require the original private kits. The final SDL2 and CityIntro pass started only after any file transfer ended and the device had cooled. A prior interrupted SDL2 sequence and thermal stop during FTE startup are excluded.
- The first Armagetron launch reached the time limit before producing a sample. For the second pass use `SDL_AUDIODRIVER=disabled` for Armagetron, reverse each GLtron pair and record timeouts separately. PipeWalker did not produce the required counters while idle. No FPS were imputed for these attempts.
- A game sample uses the elapsed microseconds between cumulative driver counters 200 frames apart in one process. A nonzero skipped-draw, skipped-map, refused-program or context-stop count disqualifies the run. The last-100-frame p99 from the driver is a partial window. It is not comparable to the 350-interval swap p99. The field data are performance checks only. They cannot certify pixel equivalence or that every shader feature is supported.

SHA-256 of the private verifier components before the Wine socket adjustment:

| Component | SHA-256 |
|---|---|
| common.py | `979b47c370716c1087da364073cc2e0d2fec73ba83f2a6f14c4c1b0b0aceaeef` |
| games-plus/suite.py | `6f4731a7a3381d20215149a63882008b72d15d1a3be4424d2dcbcb4c61eddf6d` |
| games-five/suite.py (SDL2 kit) | `3ac234a6016db788307942e964a430bb8499ef4511da98bb52c8b02385af4146` |
| d3d9.dll | `c7088ffd53144408bbfcea6a39da3e8f40f2a755669a45cc8f5241f4fe92a127` |
| d3d9_gl.dll | `fc61d2751d9e52e1bf63f4957ec7d7e11ef75fd5d1f9cda60c69782a7e6cd201` |
