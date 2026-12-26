# Display miniport for Windows 7

`poulsback.sys` is a WDDM 1.1 kernel driver for the GMA 500 (`8086:8108`) on 32-bit Windows 7. It
shows the desktop on the LVDS panel. The SGX engine stays off: a kernel thread makes every copy on
the CPU. Without a user-mode driver Windows has no Direct3D here.

## How it works

| File | Contents |
| --- | --- |
| [display.c](display.c) | GTT, pipe B with its plane and cursor, vblank interrupt |
| [engine.c](engine.c) | The software engine: one thread, one queue |
| [memory.c](memory.c) | Allocations, presents and paging as packets for the engine |
| [vidpn.c](vidpn.c) | The one mode Windows may choose |
| [driver.c](driver.c) | Entry, start and stop, capabilities, timeouts |
| [poulsback_wddm.h](../include/poulsback_wddm.h) | Private data shared with the user-mode driver |

- **Mode.** The firmware lights the panel on pipe B with its own timing and clock. The driver keeps
  both, turns the scaler and the VGA plane off and offers the panel's own size only. If pipe B or
  the LVDS port is off at the start, the driver refuses the device and Windows stays on VGA.
- **Memory.** One aperture segment, the GTT above the stolen memory. Windows puts system pages
  there; the driver has no video memory of its own. The stolen memory holds the cursor and the
  firmware's picture.
- **Copies.** Commands travel in the private data of a DMA buffer. The engine reaches surfaces
  through their pages and not through the aperture, which is uncached. Copies are 32-bit; a present
  between rectangles of different sizes takes the nearest pixel.
- **Flips.** `DxgkDdiSetVidPnSourceAddress` stores the plane base. A store that may have missed a
  vblank is reported one frame later.
- **Failures.** A timeout drops the queue and Windows goes on. Before a blue screen the driver gives
  the pipe back to the firmware's mode. An address without memory behind it shows a scratch page.

[Display hardware](../../docs/hardware/display.md) has the register facts.

## Build

On Debian or Ubuntu with `clang`, `lld`, `gcc-mingw-w64-i686`, `curl`, `unzip` and `python3`:

```sh
sh headers.sh ~/wdk          # Microsoft's headers from nuget.org, under Microsoft's licence
sh build.sh ~/wdk ~/out      # poulsback.sys, poulsback.pdb, host.exe, d3d9.exe
sh package.sh ~/out ~/keys   # ~/out/package, signed by a test certificate; needs osslsigncode
```

## Test

`wine host.exe poulsback.sys` in the output directory loads the built driver into a process with
stand-ins for the kernel, dxgkrnl and the registers. It checks start and stop, modes, paging,
copies pixel by pixel, flips, the cursor, refused input and a timeout.

For a run in Windows, use a virtual machine with the [GMA 500 model](../gma500-qemu/README.md), and
start `install.cmd` from the package as administrator. It makes the machine trust the test
certificate, so keep it to test machines. With a user-mode driver in the package, `d3d9.exe` then draws
one triangle through the system's `d3d9.dll`, reads it back and prints every step.

The registry value `TestHang` (DWORD) in the driver's key under
`HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}` stops the
engine once at that job after a start, which makes Windows recover from a timeout.

## Limits

- The driver has run in its test program only, not in Windows and not on a GMA 500. The test does not
  cover sleep and wake. There is no brightness control.
- External outputs are off.

## Licence

MIT. The code is written from the hardware documentation of this repository and Microsoft's public
WDDM documentation; it takes nothing from the GPL-only files of `kernel/`.
