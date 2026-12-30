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
- **A reset GPU.** Windows forgets queued commands when it resets the GPU and tells no one, so their
  jobs may never end. Who waits for a job or polls it a quarter of a second after the last command
  sends an empty one: if Windows refuses that, or after a wait of 30 seconds, the device is lost, and
  its waits and submissions return `EIO`. A new device works again.
- **Shared surfaces** are buffers over WDDM allocations with a fixed SGX address. Implicit sync covers
  this process; between processes dxgkrnl orders the jobs by their allocation lists.
- **Video jobs** go to the decoder with one request and no RUN command, so dxgkrnl knows no order
  between them and the SGX. The library keeps it: a job of one engine is sent once the other engine's
  jobs on its buffers have ended. The parts of a video job lie in one block of memory, its buffers are
  the process's own, never allocations.
- **Memory pressure**: only a SUBMIT waits in the miniport, up to two seconds, for memory of earlier
  jobs. A request refused for memory is repeated by the library, which waits up to two seconds for
  running jobs unless the driver asked not to wait.
- A second view of a buffer for the 2D core (`POULSBACK_BO_VIEW_2D`) is not offered.

[pbdrm_posix.h](include/pbdrm_posix.h) is included ahead of the driver's sources only (`meson.build`); the other
headers stand in for libdrm's and the Linux ones the driver names. `meson.build` also builds the
[VA driver](../../src/va/) over this library as `libpbva`, for the DLL's
[video](../nine/README.md#video). The build and the tests are
[Nine's](../nine/README.md#build).
