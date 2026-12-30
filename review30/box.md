# perf(mesa): bound fragment work by the projected draw box

## Problem and change

A long fragment program on a small triangle can consume the budget of a full draw mask. A sequence of such draws can force repeated job splits even when the geometry covers very little of the target.

On top of `4aa9a07`, use the intersection of the mask and a conservative projected bounding box for expensive, unbanded draws. The threshold for counting straight-line code still uses the whole mask. Short programs below the threshold avoid scanning vertices. The per-loop cap and band calculations retain the full mask where required.

The estimate requires filled triangles and a position matrix over a single float input with at most 4,096 rows. The code projects all 16 corners of the input bounds, including a rounding and quad margin. Unsupported shapes, unavailable data, unsafe w and non-finite bounds fall back to the original charge. A bounding box cannot account for repeated overdraw inside it. This is still a limitation of the estimate, particularly for overlapping primitives in one draw.

## Validation

Sony VAIO P VPCP11S1R, Atom Z540, GMA 500 (PowerVR SGX535), 32-bit Mesa 26.3.3 and Linux 6.1.196. Both builds used the same kernel driver. Four alternating pairs per workload at 1600×768 used swap interval zero and 3.3 seconds of timing after warm-up. The table gives medians of mean frame times.

| Workload | Base ms | Proposed ms | FPS change |
|---|---:|---:|---:|
| 32 separate 50×48 quads, 22 vector multiply-add steps | 54.3708 | 17.9956 | +202.13% |
| Same geometry, 40 steps | 139.8539 | 27.6515 | +405.77% |
| Same geometry, 3 steps | 8.6252 | 8.6137 | +0.13% |
| 32 adjacent quads covering the screen, 22 steps | 170.4810 | 170.4832 | <0.01% difference |
| One full-screen quad, 22 steps | 169.6858 | 169.6858 | <0.01% difference |
| 32 adjacent quads, 3 steps | 29.2190 | 29.7464 | −1.77% |

The two long sparse cases won every pair. The sparse workload clears the target and varies a uniform per draw. It exercises a particular combination of geometry and shader cost. These speedups cannot be extrapolated to games. In a separate 360-frame OpenArena replay, RGB hashes matched for every frame, with 584 sampled colour loads on both builds and no reported errors or skips.

For the sparse tests a CPU reference checked every RGB pixel twice per launch within two 8-bit levels. Both full RGBA readback fingerprints matched the base for every timed pair. The short diagnostic runs did not provide complete paired counters, so I am reporting elapsed time only.

All 117 i386 Gallium tests, the draw price check, documentation and changed-file format checks passed. The fixtures include 20,000 random bounding-box trials and full-target writer refusal coverage.

Additional game checks on the same hardware measured +0.39% in QuakeSpasm, +0.06% across eight GLtron pairs and −0.57% in Armagetron Advanced. Through DXVK-Sarek OpenGL Legacy, Unreal Tournament CityIntro moved from 20.383 to 20.695 FPS (+1.53%, four wins in four pairs). Camera position varies with time and the first baseline run was unusually slow. Quake and Quake II via FTE were excluded because both builds skipped the same vertex fetches. These results support a targeted optimization only. [Game results](https://github.com/Ultrarr/poulsback/tree/research/sgx535-results/field30)

[Reproduction and logs](https://github.com/Ultrarr/poulsback/tree/research/sgx535-results/review30)

## Source and attribution

The implementation comes from the fork's MIT-licensed `d1b8978` change, co-authored by Claude Opus 5.6. AI assistance was also used for integration, review, building the geometry controls and checking readbacks on the device.

## Checklist

- [x] The title passes the project checker.
- [x] The compiler budgeting documentation and affected Gallium tests are updated.
