# A libdrm for Windows

poulsback's Gallium driver talks to Linux through libdrm, `poll`, `mmap` and sync files. `pbdrm.c`
gives it the same calls in a Windows process, so that the driver's sources are the same on both
systems. Its user is `pbd3d9.dll` ([Nine](../nine/README.md)), which passes the way to the miniport
([pbdrm.h](include/pbdrm.h)).

| In the process | In the miniport |
| --- | --- |
| Descriptors, buffer handles, sync objects, sync files, the implicit order of jobs on a buffer | Buffers, contexts, code uploads, the checks and the run of a job |

[poulsback_wddm.h](../include/poulsback_wddm.h) defines the requests. Their structures are those of
the [Linux interface](../../include/uapi/poulsback/).

- **A job** goes twice: SUBMIT has it checked and kept, then a RUN command through `pfnRenderCb`
  starts it, so that dxgkrnl orders it with other processes' work. If RUN is refused, CANCEL drops
  the job.
- **The outcome** is a word of a page that the miniport writes, and an event wakes the waiters.
- **Shared surfaces** are buffers over WDDM allocations with a fixed SGX address. Implicit sync covers
  this process; between processes dxgkrnl orders the jobs by their allocation lists.
- **Memory pressure**: the miniport never waits in a request. The library waits for running jobs, up
  to two seconds, unless the driver asked not to wait.
- A second view of a buffer for the 2D core (`POULSBACK_BO_VIEW_2D`) is not offered.

[pbdrm_posix.h](include/pbdrm_posix.h) is included ahead of the driver's sources only (`meson.build`); the other
headers stand in for libdrm's and the Linux ones the driver names. The build and the tests are
[Nine's](../nine/README.md#build).
