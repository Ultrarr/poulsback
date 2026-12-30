# perf(compiler): pack opaque RGB uniforms and shorten solid colour blends

## Problem and change

A fragment shader that returns `vec4(col, 1.0)` for a `vec3` uniform used the floating-point path. A packed uniform used for blending also needed a move to PA0 before SOP2. This branch combines two optimisations on top of `61843b1`.

* For an unchanged RGB source with a literal opaque alpha, read three validated dwords and supply 255 in the high byte. Using a double intermediate avoids an extra rounding step at the conversion boundaries. The buffer can end at blue. Short buffers, NaNs and out-of-range inputs fail the range check.
* Let a full-mask SOP2 read the packed word directly from SA 0–63 for an eligible unfogged move. Keep the translucent task's primary attribute allocation. Reverse subtraction swaps the inputs as before. Partial masks, split equations and paths that need premultiplication keep their existing code.

## Validation

The combined tree passed the project and formatting checks, 117 i386 Gallium tests and the draw price check. The uniform fixture used 18,153 instructions against 18,115 in the stored reference (+0.21%). All 88 userspace CPU suites passed in both strict and UBSan builds, including 138,681,412 fragment backend checks per build. Tests cover the RGB buffer boundary, all 255 rounding boundaries, shader reuse after a uniform change, blend equations and partial write masks.

On a Sony VAIO P VPCP11S1R (Atom Z540, GMA 500 / SGX535, Debian i386, Mesa 26.3.3, Linux 6.1.196), I rebuilt both trees with the release profile and LTO. Nine RGBA8 scenes matched across all 589,824 pixels. Two full back-buffer hashes also matched across the UI runs.

Eight alternating pairs compared the median of run means for a 960×540 GLX application on a 1600×768 XFCE desktop. Each run included 192 timed steps following 24 warm-up steps.

| Workload | Upstream (ms) | Combined (ms) | Lower time in pairs |
|---|---:|---:|---:|
| List redraw, back buffer only | 7.699 | 7.272 | 7/8 |
| List with a sliding translucent panel, back buffer only | 8.217 | 7.801 | 8/8 |
| List including swap and XSync | 16.715 | 16.738 | 3/8 |
| Moving the window while redrawing it | 33.450 | 32.792 | 7/8 |

The back-buffer measurements include glFinish. The small change during movement left p95 essentially unchanged (52.70 to 52.65 ms). The running X server and Xfwm4 used the same system drivers throughout. I also ran Sway with each Mesa build on a private 60 Hz headless output using the SGX535 GLES renderer. Moving an opaque or translucent terminal changed frame callback intervals by at most 0.3% in the aggregate. These measurements do not establish a general improvement in desktop smoothness.

Earlier [targeted measurements](https://github.com/Ultrarr/poulsback/tree/research/sgx535-results/field30) on `4aa9a07` gave the combined build 11.7% higher throughput for solid tiles and 39.5% for overlapping translucent panels. Textured sprites were essentially unchanged. These measurements predate the upstream build changes. The benefit depends on the draw shape.

[Desktop scenarios, raw data and reproduction](https://github.com/Ultrarr/poulsback/tree/research/sgx535-results/desktop30)

## Source and attribution

Based on Poulsback's MIT-licensed compiler and Gallium code and the fork's experiments `b908c0b` and `7622881`. AI assistance was used to integrate the compiler paths, write fixtures and analyse device measurements. The checks above cover the combined tree.

## Checklist

- [x] The title passes the project checker.
- [x] The compiler documentation, comments and tests reflect the change.
