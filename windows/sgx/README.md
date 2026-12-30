# The SGX engine and the video decoder in the Windows kernel

The Linux driver's SGX engine and video decoder for a Windows 7 display miniport. The files of
[kernel/engine](../../kernel/engine/) and [kernel/video](../../kernel/video/), the address spaces of
[kernel/memory](../../kernel/memory/) and the encoders and checks they use are compiled unchanged.
This directory has what Linux gives them there.

| File | Contents |
| --- | --- |
| [sgx.h](sgx.h) | What the miniport calls: start and stop, clients, surfaces, requests, jobs |
| [escape.c](escape.c) | The requests of [poulsback_wddm.h](../include/poulsback_wddm.h), jobs from SUBMIT to their end |
| [bo.c](bo.c) | Buffers and their budget, surfaces over WDDM allocations |
| [vm.c](vm.c) | The Linux address space code, and a change of pages under a fixed address |
| [device.c](device.c) | Reset, interrupt and the parts of the Linux device that have no use here |
| [video.c](video.c) | The decoder's permission, start and interrupt |
| [sched.c](sched.c) | Fences, reservations and the job scheduler, as Linux 6.18 defines them |
| [kpi.c](kpi.c), [kpi.h](include/kpi.h) | Locks, waits, work queues, tables and the rest of the Linux interface |
| [os.h](os.h), [os_nt.c](os_nt.c) | The system under it all: the Windows 7 kernel |

- **Jobs.** SUBMIT gives a job to the Linux scheduler with one more fence in front of it, the gate. A
  RUN command opens the gate, so dxgkrnl decides when a job runs. Jobs of different clients that use
  one surface run in the order of their RUN commands. In a timeout Windows forgets the commands that
  wait, so the miniport then drops every job that no command has started.
- **Surfaces.** Each client sees an allocation at an address of its own that never changes. The pages
  behind it do: before Windows moves them, the miniport waits for the jobs and takes them away. A job
  that runs without its pages ends with `-EFAULT`.
- **Memory.** Buffers take at most 256 MiB or a third of the machine's memory. A SUBMIT may wait up to
  two seconds for memory of earlier jobs; other requests answer `-ENOSPC` at once.
- **Losses.** As under Linux the engine resets the core when a job makes no progress, but after 1.5 seconds:
  after two Windows resets the driver itself, and the desktop goes on without Aero. The
  context that hung is lost and the others go on. Its address space keeps its tables until the machine
  restarts, but after the reset the core never loads them again. So, unlike under Linux, its surfaces
  may lose their pages, and the pages of its buffers are free again once the client has closed them:
  else the buffers of a few lost clients would fill the 256 MiB. A lost job's scene, at most 1 MiB, stays.
  Sixteen lost address spaces, or six losses in a minute, are the engine's limit. `sgx_halt` is for a
  core that the engine gave up: it stays in reset and no job, recovery or wake starts it. After a loss
  the SGX runs again after a stop only when the machine has restarted. Each reset, each client's
  end and, once a minute, a new buffer log a line `memory at` with what is used and kept.
- **Video decoder.** `sgx_video_start` boots the project's own
  [firmware](../../docs/hardware/video-firmware.md), which is in the driver; before that call nothing
  touches a register of MSVDX. No request of a client reaches it yet: SUBMIT is for the SGX, and the
  tests call the Linux driver's ioctl. A video job starts at once, without a RUN command, so whoever
  draws its picture waits for it first. It takes the buffers of its own client in the general range of
  addresses, so never a WDDM allocation. A page fault costs one picture. A job that hangs for 1.5
  seconds puts the decoder on hold until the machine restarts, and 3D goes on. The unit may still write
  then, so its last client's buffers stay allocated. From that moment the buffers of lost 3D clients
  stay too: nothing tells which spaces the unit still sees. The unit takes 4.5 MB of the nonpaged pool.
- **Time.** Waits, limits and the minute of the losses follow the clock interrupt, in steps of about
  16 ms. The performance counter may jump: when it is the HPET, Windows can count one turn of that
  32-bit timer too many, 43 seconds. Only polls of a register use it: most end in microseconds, and
  none may take more than 100 ms. A delayed work gets a step more than its delay, because the engine
  takes a TA that waits 10 ms for idle and aborts it; a wait of 100 ms or more may end a step early.
- **Views.** Windows 7 has no read-only view of pages for a process, so a client can write its own
  status page. Only that client reads it.

## Build and test

On Debian or Ubuntu with `gcc-mingw-w64-i686` and Wine for 32-bit programs:

```sh
sh build.sh ~/sgx && wine ~/sgx/sgx-test.exe
```

`sgx-test.exe` is the whole kernel part in one process ([os_test.c](test/os_test.c)) on the registers
of the [QEMU model](../gma500-qemu/README.md). It checks 2D jobs pixel by pixel, cancelled jobs,
several clients on one surface, moved pages, a hang and a fault of the 2D core, a surface
that moves on after a loss, the memory after many losses and hundreds of clients, and a halted core.
Of the decoder it checks the boot, pictures of two clients, sleep, a fault and a hang. The model decodes
nothing: it follows the commands and paints a pattern where the picture goes.

`pbsgx.dll` is the same for the [user-mode driver's tests](../nine/README.md):
`DDI_SGX=C:\path\pbsgx.dll nine-dll.exe full DIR`. The model draws no triangles, so pixels of 3D are
not checked. `SGX_FAIL="UNIT FAULT JOB"` stops one unit at that job: unit 1 is the TA, 2 the raster,
3 the 2D core, 4 the microkernel, 5 the video decoder, and FAULT is 1 for a page fault, 0 for a hang.

`sh build.sh OUT HEADERS` compiles the objects for the driver;
[the miniport's build](../miniport/README.md#build) does that.

## Limits

- The decoder has run in Wine only, on a model that decodes nothing.
- The metrics of the Linux driver's debugfs are absent; `sgx_report()` writes the engine's and the
  decoder's own counters to the log.

## Licence

GPL-2.0-only, as the Linux engine. A driver that contains it is GPL-2.0-only as a whole.
