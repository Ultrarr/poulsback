# perf(mesa): share write-combined storage across small sampler images

**Archived experiment.** Superseded by separate adaptive packing research. The branch was retired. The [tested patch](patches/packed.patch) remains available for comparison.

## Problem and change

A frame can hit its BO limit while it still has room for more geometry. After the first migration in a picture, private 2D sampler images of up to 256 KiB can share a 512 KiB write-combined BO. Each view retains its own address, bounds, mip layout and parent reference. Writable targets get separate storage. The kernel limit remains 128 BOs. The frame can retain 160 texture references.

The first implementation charged deleted views by their size. That understated the storage retained when only one view survived. This version counts each retained parent once. The fixture fills the 32 MiB budget with 128 views of 64 parents and checks the split on a new parent. Freed ranges stay unavailable until the entire pack dies. Sparse survivors can therefore increase memory retention and unrelated views can share a fence. The smaller 128-reference proposal is an alternative.

## Validation

I compared this branch against `4aa9a07` on a Sony VAIO P VPCP11S1R with an Atom Z540, GMA 500 (SGX535), 32-bit Mesa 26.3.3 and Linux 6.1.196. All builds used the same kernel driver. Presentation used 1600×768, swap interval zero and debug disabled.

OpenArena 0.8.8 ran `demo088-test1` with the OpenGL 1 renderer and `r_picmip 1`. Two blocks ran in opposite order with 700 intervals each after swap 200. These are medians of the per-run results.

| OpenArena | Base | Proposed |
|---|---:|---:|
| FPS | 14.281 | 15.765 |
| p99 frame time, ms | 120.065 | 111.133 |
| Intervals over 100 ms out of 1,400 | 149 | 44 |

FPS rose 10.39% (+10.40% and +10.38%), and p99 fell 7.44%. These numbers include both storage sharing and the larger reference table. The 128-reference-only comparison reached 14.626 FPS. In a separate replay, all 360 RGB frame hashes matched, with zero reported skips or errors. The `colour_loads_sampled` counter fell from 584 to 363 at the same 44,843,016 GPU vertices.

All 117 Gallium tests and the separate draw price check passed on i386. The project documentation and changed C files passed the project and formatting checks. The arrays fixture used 11 more CPU instructions than the stored 29,195 reference. Long-running fragmentation under texture churn still needs separate measurement.

### Control games and remaining risk

QuakeSpasm demo1 moved from 52.251 to 52.011 FPS (−0.46%) and from 33.675 to 33.839 ms p99 (+0.49%) over four runs per build. Each control run measured 350 intervals after swap 200.

In Freedoom 2 demo1 (GLBoom+), the first two pairs showed a 6.42% p99 increase. Eight more balanced pairs on the same segment showed a 2.49% decrease. Across all ten pairs, median FPS went from 42.868 to 42.301 (−1.32%) and median p99 from 41.411 to 40.551 ms (−2.08%). The proposed build was slower in eight pairs. It had 81 intervals over 40 ms versus 43 out of 3,500 each. One 36.78 FPS run accounted for 42 of the 81. All runs are included. I would keep this as a draft until the slow segment has been profiled and retention under churn is understood.

[Reproduction and logs](https://github.com/Ultrarr/poulsback/tree/research/sgx535-results/review30)

## Source and attribution

Based on the MIT-licensed Poulsback driver and the fork's earlier `d4ff91a` experiment. AI assistance was used for reviewing storage ownership, correcting the byte budget and extending the fixtures, and for validating the result on the device.

## Checklist

- [x] The title passes the project checker.
- [x] The texture documentation and the affected tests are updated.
