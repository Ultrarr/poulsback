# Display miniport for Windows 7

`poulsback.sys` is a WDDM 1.1 kernel driver for the GMA 500 (`8086:8108`) on 32-bit Windows 7. It
shows the desktop on the LVDS panel and runs the SGX for the [user-mode driver](../nine/README.md). A
kernel thread makes presents and paging on the CPU. Without a user-mode driver Windows has no
Direct3D here.

## How it works

| File | Contents |
| --- | --- |
| [display.c](display.c) | GTT, pipe B with its plane and cursor, vblank interrupt |
| [engine.c](engine.c) | The software engine: one thread, one queue |
| [sgx.c](sgx.c) | The way to the [SGX engine](../sgx/README.md): requests, jobs, pages, interrupt |
| [video.c](video.c) | The start and the interrupt of the [video decoder](../sgx/README.md) |
| [memory.c](memory.c) | Allocations, presents and paging as packets for the engine |
| [vidpn.c](vidpn.c) | The modes Windows may choose |
| [vbt.c](vbt.c) | The panel's size from the video BIOS |
| [driver.c](driver.c) | Entry, start and stop, capabilities, timeouts |
| [poulsback_wddm.h](../include/poulsback_wddm.h) | Private data shared with the user-mode driver |

- **Mode.** The firmware lights the panel on pipe B. The driver keeps its clock, totals and blanking,
  turns the scaler and the VGA plane off and starts at the panel's own size. That size comes from
  the table in the video BIOS, since a graphics mode of the video BIOS, such as the one of the Windows
  logo, runs the pipe at its own size between borders. If pipe B or the LVDS port is off at the
  start, or the timing does not fit the panel, the driver refuses the device and Windows stays on VGA.
- **Smaller modes.** For full-screen games the driver also offers 1024x768, 800x600 and 640x480 where
  they fit the panel. The panel keeps its timing, and the
  [panel fitter](../../docs/internals/kernel/display.md#panel-scaling) enlarges the picture: in its own
  shape between black borders, which is the default of Windows, or over the whole panel. Windows
  gets no unscaled small picture. A mode change stops the pipe, so the screen is dark for up to a second.
- **Panel power.** The panel is dark while its timing changes, as in gma500: with its power on the
  registers may be locked. The driver reads no register of a stopped pipe but `PIPECONF` and the
  plane's control ([HW-DISP-001](../../docs/re/register.md#hw-disp-001)).
- **Permission to start.** The DWORD `Armed` in `HKLM\SYSTEM\CurrentControlSet\Services\poulsback` is
  1 after an installation. The driver sets it to 0 on the disk before it touches the hardware, and
  without it refuses the device. After a crash or a dark screen the next boot is on VGA.
  `keep.cmd` sets 2, which stays, and refuses while the driver does not run. The code is the update
  agent's [armed.h](../update-agent/windows/armed.h).
- **Brightness.** The driver sets the backlight's duty cycle in percent of its period. The brightness
  methods of a VAIO P's ACPI only ask the display driver for the same.
- **SGX.** `Sgx` in the same key is its own permission, with the same values. After a crash with the
  SGX the next boot has the picture and no 3D. While Windows recovers from a timeout a 2 becomes a 0,
  so that a crash there does not repeat, and the driver deletes the value when the SGX is lost.
- **Video decoder.** `Video` in the same key is the permission for MSVDX, with the same values, and
  counts only with the SGX's. It is absent after an installation, and then nothing touches the
  decoder's registers. A hang of the decoder does not change it: the picture and 3D go on, and the
  decoder works again after a restart of the machine. While it runs, `PBWDDM_ADAPTER_VIDEO` tells the
  user-mode driver.
- **Memory.** One aperture segment, the GTT above the stolen memory. Windows puts system pages
  there; the driver has no video memory of its own. The stolen memory holds the cursor and the
  firmware's picture.
- **Jobs of the SGX.** `DxgkDdiEscape` takes buffers and jobs from the user-mode driver, and a RUN
  command starts a job at its turn in the queue. Jobs overlap, but fences are reported in the order
  of the queue. A copy, and a change of pages that the SGX can see, wait until the jobs have ended.
  Windows may put several paging operations into one buffer; all its packets run in order.
  Where the chip has no known SGX, it stays off and the user-mode driver refuses to open
  ([softpipe in Windows](../nine/README.md#softpipe-in-windows)).
- **Copies.** Commands travel in the private data of a DMA buffer. The engine reaches surfaces
  through their pages and not through the aperture, which is uncached. Copies are 32-bit; a present
  between rectangles of different sizes takes the nearest pixel.
- **Flips.** Windows asks `DxgkDdiPresent` first, without a DMA buffer, and it accepts only a primary
  surface. `DxgkDdiSetVidPnSourceAddress` then stores the plane base. A store that may have missed a
  vblank is reported one frame later. Flips that do not wait take the same way: the plane takes its base
  at the vblank anyway.
- **Sleep.** Windows lets every job end first. The interrupt of the SGX is masked from the sleep until the
  engine has programmed the core again: up to then the engine leaves the core's events alone, and an
  unmasked line would interrupt for ever.
- **Failures.** A timeout drops the queue, waits until the SGX engine has ended or recovered its jobs,
  and Windows goes on, with 3D for every program that starts again. Windows may also forget a RUN command
  that came after the drop. The user-mode driver sends empty commands while it waits, and the first of
  them that runs ends the client's earlier jobs that no RUN has taken. When the engine gives the core
  up, such as at the sixth loss in a minute, the driver holds it in reset until the machine restarts: the
  picture stays, 3D is off, and the interrupt of the SGX stays masked, since nothing could clear it.
  The driver does not report the job that met such a loss, so that Windows resets it once and closes
  every 3D device: else the desktop may stay away while a program keeps its lost device.
  If the engine neither ends nor recovers a job, Windows stops with a blue screen, since the SGX
  could still write to memory. Before a blue screen the driver shows the VGA plane in the middle of the
  panel, as the video BIOS does in its 640x480 mode. An address without memory behind it shows a scratch page.

[Display hardware](../../docs/hardware/display.md) has the register facts.

## Build

On Debian or Ubuntu with `clang`, `lld`, `gcc-mingw-w64-i686`, `curl`, `unzip` and `python3`:

```sh
sh headers.sh ~/wdk          # Microsoft's headers from nuget.org, under Microsoft's licence
sh build.sh ~/wdk ~/out      # poulsback.sys, poulsback.pdb, host.exe, pbsys.dll, d3d9.exe, modes.exe,
                             # video.exe, dxva.exe
sh package.sh ~/out ~/keys   # ~/out/package, signed by a test certificate; needs osslsigncode
```

## Test

`wine host.exe poulsback.sys` in the output directory loads the built driver into a process with
stand-ins for the kernel, dxgkrnl and the registers. It checks start and stop, modes and their scaling, paging,
copies pixel by pixel, flips, the cursor, refused input, a timeout, the video decoder's trial start and
sleep, and hangs of the SGX up to the last.

`pbsys.dll` loads the driver in the same way with the [model of the SGX](../sgx/README.md#build-and-test)
and serves the user-mode driver's tests, where it runs their jobs through the driver's DDIs:
`DDI_SGX=C:\path\pbsys.dll PB_SYS=C:\path\poulsback.sys nine-dll.exe full DIR`. `SGX_FAIL` works as
there.

For a run in Windows, use a virtual machine with the [GMA 500 model](../gma500-qemu/README.md), and
start `install.cmd` from the package as administrator. It makes the machine trust the test
certificate, so keep it to test machines. The driver starts after a restart, once; set `Armed` to 2 for
more. With a user-mode driver in the package and `Sgx` set or softpipe allowed, `d3d9.exe` then draws one triangle through the system's
`d3d9.dll`, reads it back and prints every step.

With `Video` set to 2 beside `Armed` and `Sgx`, the driver starts the [video
decoder](../sgx/README.md) too. `video.exe 30` prints the adapter's flags, sends pictures through
`D3DKMTEscape` for 30 seconds without a user-mode driver and compares what comes back. It expects the
pattern that the GMA 500 model paints instead of decoding, so on a real GMA 500 every picture counts as wrong.

`dxva.exe 200` decodes 200 H.264 pictures through the system's `dxva2.dll` and the [user-mode
driver](../nine/README.md#video) and shows them in a window. Its first picture holds raw pixels, which
it knows, and the others repeat it. It names what the first and the last surface hold: decoded pixels
on a real GMA 500, the pattern on the model.

On a real machine start `try.cmd` instead. It installs the driver, allows it one start and restarts.
`check.cmd` then waits 20 seconds after the logon and asks Windows whether the driver runs. If it
does not, the window says so; otherwise it asks whether the picture is good. Without an answer within a
minute the machine restarts into VGA (Alt+Tab finds a covered window); if it hangs earlier, the power button leads there too. After a
good answer `keep.cmd` lets the driver start always. After a failed start `try.cmd` gives the next one,
with the same package or a newer one; an older package leaves the installed driver.

The SGX comes after the picture. `try3d.cmd` allows it one start, lets Aero run without Windows'
rating of the machine and restarts, `check.cmd` asks again, and `keep.cmd` then keeps both. Without
an answer, or after a hang and the power button, the next start has the picture alone. `off3d.cmd`
takes 3D away later, in safe mode too.

`modes.cmd` then shows a test card in every smaller mode: a round circle between black borders, and
the same card over the whole panel with a wide circle. Every card goes away after eight seconds. In the
GMA 500 model both look alike, since it does not scale.

The driver writes its messages to the string list `Log` of the service's key: at every load, so that it
tells of this boot, right before it touches the hardware, and after the start. A driver without the
permission says so there. `report.cmd` collects them with the system's event log, the installation log
and the small dumps.

The registry value `TestHang` (DWORD) in the driver's key under
`HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}` stops the
engine once at that job after a start, which makes Windows recover from a timeout.

## Limits

- The driver has run on the GMA 500 model only, not on a GMA 500. Brightness has a host test only.
- External outputs are off.
- GDI draws on the CPU: the driver does not offer Windows 7's GDI acceleration (`DxgkDdiRenderKm`). In
  cached memory a copy takes the Atom 6.5 to 9 ns a pixel, by its
  [measured rate](../../docs/internals/kernel/memory.md), and the 2D core
  [8 to 11, or 20 for small ones](../../docs/hardware/2d.md#measured-turned-copies). ClearType text would need
  the 3D core, which the window manager already keeps busy. A gain is left in memory, one copy of every
  window, and in the copy of a window's changed part into its texture.

## Licence

The files here are MIT: they are written from the hardware documentation of this repository and
Microsoft's public WDDM documentation. The built `poulsback.sys` contains [the SGX
engine](../sgx/README.md#licence), so it is GPL-2.0-only as a whole.
