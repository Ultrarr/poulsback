# perf(compiler): pack RGB uniforms with literal opaque alpha

> Archived individual proposal. See the [combined proposal](../desktop30/pr.md) and [desktop measurements](../desktop30/README.md).

## Problem and change

A shader returning `vec4(col, 1.0)` with a `vec3` uniform previously took the floating-point colour path. The equivalent four-component uniform already had a packed path. Starting from `4aa9a07`, the compiler can request a packed three-component constant when the RGB channels pass the range check and the output alpha is a literal one.

The draw reads exactly three dwords and fills the high byte with 255. It uses a double-precision intermediate for the product with 255 to match the device conversion at half steps. The range check rejects short buffers, NaNs and values outside [0, 1]. The existing vector and scalar forms keep their own conversion rules.

## Validation

On a Sony VAIO P VPCP11S1R with Atom Z540, GMA 500 (SGX535), 32-bit Mesa 26.3.3 and Linux 6.1.196, four paired runs per case alternated the build order at 1600×768 with swap interval zero. Each run measured three seconds after warm-up. Numbers are medians of mean frame times, with FPS changes computed from those medians.

| Single full-screen draw | Base ms | Proposed ms | FPS change |
|---|---:|---:|---:|
| RGB uniform and literal alpha | 9.7850 | 7.9896 | +22.47% |
| RGBA uniform control | 8.0427 | 7.9911 | +0.65% |

The RGB case improved in all four pairs, by 17.76–25.42%. This measures the specific shader shape. All 589,824 RGBA8 pixels across nine scenes matched the baseline, including the rounding-boundary scene.

The tests cover all 255 half steps, short buffers, an unrelated fourth word, invalid inputs and non-opaque alpha. A Gallium fixture changes the uniform and changes it back with the buffer ending at blue, checking that the shader stays linked and the packed word follows each draw.

All 117 i386 Gallium tests and the project and formatting checks passed. The uniform draw fixture used 18,153 CPU instructions against a stored reference of 18,115 (+0.21%), within the project's draw price limit. All 88 CPU suites passed in both strict and UBSan builds (138,616,802 fragment backend checks per build). Three Gallium cases initially timed out after 30 seconds on the shared build host. The full suite passed with the longer timeout. The device run used `21be69f`. The final commit changes a fixture and a comment.

I also linked the change with the SOP2 blend shortcut and repeated the nine readbacks. All 589,824 RGBA8 pixels matched the baseline again. The timing table uses the RGB change alone.

A 1600×768 2D test with 96 solid RGB tiles gained 9.83% over the baseline. The mixed scene gained 9.84%. Textured sprites alone showed no consistent improvement (−0.16%). Two SDL2 games using DXVK-Sarek OpenGL Legacy showed no consistent benefit (−1.79% and −0.36% median FPS in The Legend of Edgar and Blob Wars: Attrition, respectively, with two wins in four pairs per game). [2D controls and Sarek results](https://github.com/Ultrarr/poulsback/tree/research/sgx535-results/field30)

[Reproduction and logs](https://github.com/Ultrarr/poulsback/tree/research/sgx535-results/review30)

## Source and attribution

Based on the MIT-licensed Poulsback code and the fork's `b908c0b` experiment. AI assistance was used for integration with the reduction cache, fixture development and hardware validation.

## Checklist

- [x] The title passes the project checker.
- [x] The compiler documentation and the affected tests are updated.
