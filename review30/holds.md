# perf(mesa): retain up to 128 texture references per frame

**Archived experiment.** Superseded by separate adaptive packing research. The branch was retired. The [tested patch](patches/holds.patch) remains available for comparison.

## Problem and change

Frames that have space for another buffer can still split when they retain 96 texture references. This patch raises that reference limit to 128. It leaves the per-job BO limit, the 32 MiB deleted-texture budget and upstream's adaptive vertex stream intact. The model tests exercise new and repeated references at capacity.

This is the smaller alternative to sharing storage across sampler images. Please evaluate the two independently. The shared-storage experiment already raises the reference limit to 160.

## Validation

I compared this branch against `4aa9a07` on a Sony VAIO P VPCP11S1R with an Atom Z540, GMA 500 (SGX535), 32-bit Mesa 26.3.3 and Linux 6.1.196. All builds used the same kernel driver. Presentation used 1600×768, swap interval zero and debug disabled.

OpenArena 0.8.8 ran `demo088-test1` with the OpenGL 1 renderer and `r_picmip 1`. Two blocks ran in opposite order with 700 intervals each after swap 200. These are medians of the per-run results.

| OpenArena | Base | Proposed |
|---|---:|---:|
| FPS | 14.281 | 14.626 |
| p99 frame time, ms | 120.065 | 121.593 |
| Intervals over 100 ms out of 1,400 | 149 | 129 |

The FPS change was +2.41% (+1.51% and +3.32% in the two blocks). With only two runs per build this is a small signal. The p99 increased by 1.27%. In a separate replay, all 360 RGB frame hashes matched, with zero reported skips or errors. The `colour_loads_sampled` counter fell from 584 to 564 at the same 44,843,016 GPU vertices.

All 117 Gallium tests and the separate draw price check passed on i386. The project documentation and changed C files passed the project and formatting checks. The trade-off is room for 32 more references per context and potentially longer image lifetimes.

Control runs measured 350 intervals after swap 200. QuakeSpasm demo1 went from 52.251 to 52.435 FPS and p99 from 33.675 to 33.195 ms across four runs per build. In two runs per build of Freedoom 2 demo1 (GLBoom+), the medians moved from 42.791 to 43.150 FPS and from 41.687 to 40.477 ms. These differences are small.

[Reproduction and logs](https://github.com/Ultrarr/poulsback/tree/research/sgx535-results/review30)

## Source and attribution

Based on the MIT-licensed Poulsback driver and the fork's earlier `a115383` experiment. AI assistance was used for integration with the adaptive frame stream and test updates, and for validating the result on the device.

## Checklist

- [x] The title passes the project checker.
- [x] The texture documentation and the affected tests are updated.
