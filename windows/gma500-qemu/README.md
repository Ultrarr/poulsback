# GMA 500 model for QEMU

Device `gma500` (Poulsbo, PCI `8086:8108`) for QEMU 8.2.2, to work on a driver without the hardware.

## Build

```sh
patch -p1 < qemu-8.2.2-gma500.patch
./configure --target-list=i386-softmmu --enable-slirp && ninja -C build
```

The VGA BIOS is SeaBIOS 1.16.3's with `seabios-vgabios-gma500.patch`. `mkrom.py` adds a video BIOS
table with a 1600x768 panel; its blanking times are ordinary ones, not a panel's.

## Run

```sh
qemu-system-i386 -M pc -cpu max -m 2048 -smp 2 -vga none -device gma500,id=gpu,addr=2 \
    -drive file=disk.img,format=raw,if=ide -nic none -d guest_errors,unimp -D gma500.log
```

- The machine is `pc`, not `q35`, with at most 3064 MB. A network card needs `romfile=`.
- The device works without a driver as VGA and VBE, 1600x768 included.
- The log holds a driver's errors: unmapped accesses, unknown commands, writes to read-only registers,
  reads of a stopped pipe's registers and changes of the panel's timing while its power is on. The last
  two pass here, but a machine may hang or ignore them. A machine's own video BIOS makes some too.
- `romfile=` takes the video BIOS of a real machine, copied from its memory at 0xC0000 with the last byte
  corrected so that the sum is 0. A machine's system BIOS names the panel through `int 15h`,
  `AX=5F40h`, as a number in `CL` that counts from 1; SeaBIOS does not, so without a change the video BIOS lights a 1024x768 panel.
  The copy also holds the address of that machine's stolen memory: give the same one as `stolen-base=`
  with less RAM below it, for 0x7F800000 `-m 2040`. With another address the screen stays black.

## What it models

Modelled: PCI configuration and the four BARs, stolen memory, the GTT and its aperture, both display
pipes with plane and cursor, the vertical blank and interrupt tree, the SGX page tables with their
faults, the 2D core and the SGX soft reset. After a reset pipe B runs at the panel's timing with the
scaler on, as the firmware leaves it. After a wake from S3 (`system_wakeup`) the panel, the pipes and the
GTT are off, as no video BIOS runs then.

Simplified or missing:

- **The 3D core draws nothing.** TA and 3D jobs check their addresses and end after a set time.
- The microkernel's code does not run; its protocol is modelled.
- Parameter memory never runs out and visibility counters stay 0.
- **MSVDX decodes nothing.** A stand-in takes the firmware's upload and then answers in its place. For
  each picture it walks the page tables, reads the commands for the size and the addresses, and paints
  an NV12 pattern there: diagonals in the brightness, which move with each picture, on one colour. The
  firmware's code does not run, so an error in the bitstream or in most commands shows nowhere.
- EDID, SDVO and MSI are missing.
- An interrupt bit stays set while its source is active. The chip's behaviour is not known.

In QEMU's monitor `qom-set /machine/peripheral/gpu hang 3d` leaves the next job without an answer
and `fault 3d` gives it a page fault; `ta`, `2d`, `mk` and
`ved`, the video decoder, work too.

poulsback's Linux driver starts on it, shows a 1600x768 desktop, draws 2D as calculated and recovers
from each of those hangs and faults with one reset. That was before the reset state had a lit pipe B.
