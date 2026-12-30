# perf(compiler): read packed uniform colours directly in full-mask SOP2 blends

> Archived individual proposal. See the [combined proposal](../desktop30/pr.md) and [desktop measurements](../desktop30/README.md).

## Problem and change

A solid uniform colour already occupies one packed secondary attribute (SA) word. The blend epilogue copied that word to PA0 before emitting SOP2. On top of `4aa9a07`, this change feeds the SA operand directly to the final SOP2. A qualifying draw now needs one instruction instead of two. The translucent task still reserves a primary attribute.

The shortcut requires an unfogged MOV from SA 0–63 and a full write mask. A split equation, a premultiplication step, a partial write or a colour already in PA0 keeps its existing path. Reverse subtraction still swaps both inputs. The change is confined to the fragment linker, its tests and documentation.

## Validation

Sony VAIO P VPCP11S1R, Atom Z540, GMA 500 (SGX535), 32-bit Mesa 26.3.3, Linux 6.1.196 with the same Poulsback kernel module for both builds. At 1600×768 with swap interval zero, I compared four alternating pairs per case. The times are medians of mean frame times. FPS changes use the ratio of those medians.

| Four full-screen layers | Base ms | Proposed ms | FPS change |
|---|---:|---:|---:|
| Source alpha | 30.7554 | 20.1639 | +52.53% |
| Additive | 30.7552 | 20.1873 | +52.35% |
| Blending disabled | 9.6898 | 9.7057 | −0.16% |

Both blend workloads improved in all four pairs. These are targeted shader measurements. Game workloads may never use this shape.

Nine 256×256 RGBA8 cases matched the baseline byte for byte, including reverse subtraction, partial writes and RGB with blending. The CPU test exercises all 256 alpha values with full and partial masks, both subtraction orders, MIN/MAX and split equations. Masked channels must stay exact.

All 117 i386 Gallium tests, the draw price check and the project and formatting checks passed. All 88 CPU suites passed in both strict and UBSan builds (138,681,359 fragment backend checks per build). Three Gallium cases initially timed out after 30 seconds on the shared build host. The full suite passed with the longer timeout. The device run used `aa0fdb1`. The final commit adds CPU tests only.

A second build with both this change and the RGB uniform shortcut matched all 589,824 reference pixels again. The timing table uses this change alone.

With 24 overlapping translucent rectangles, the proposed build gained 38.69% over the baseline in a 1600×768 2D test. It gained 25.13% in a mixed scene. Textured sprites alone showed no consistent improvement (−0.93%). Two SDL2 games using DXVK-Sarek OpenGL Legacy showed no consistent benefit (−1.16% and −1.81% median FPS in The Legend of Edgar and Blob Wars: Attrition, respectively, with two wins in four pairs per game). [2D controls and Sarek results](https://github.com/Ultrarr/poulsback/tree/research/sgx535-results/field30)

[Reproduction and logs](https://github.com/Ultrarr/poulsback/tree/research/sgx535-results/review30)

## Source and attribution

Based on the existing MIT-licensed Poulsback compiler and the fork's earlier `7622881` experiment. AI assistance was used to adapt the code, extend the tests and analyse the hardware runs.

## Checklist

- [x] The title passes the project checker.
- [x] The compiler documentation and the affected tests are updated.
