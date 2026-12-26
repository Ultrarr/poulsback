# Windows 7 port

Work towards a WDDM 1.1 driver for the Intel GMA 500 on 32-bit Windows 7, with Direct3D 9 from
Gallium Nine on poulsback's Gallium driver. Nothing here belongs to the product build: `make check`,
the kernel module and the packages do not use it.

| Directory | Contents | Checked |
| --- | --- | --- |
| [nine](nine/README.md) | Gallium Nine on the Mesa release poulsback uses, and a layer for the Direct3D 9 driver interface (DDI) of Windows | Pictures and speed on a GMA 500 under Linux; the DDI layer in Wine and Windows 7 with software rendering |
| [miniport](miniport/README.md) | The display miniport: the desktop on the panel, copies on the CPU | Its test program in Wine |
| [training-driver](training-driver/README.md) | A kernel driver that writes one line, and one that makes a blue screen | Windows 7 in a virtual machine |
| [update-agent](update-agent/README.md) | Runs jobs in Windows 7 from Linux without hands on the machine, dumps included | Windows 7 in a virtual machine |
| [gma500-qemu](gma500-qemu/README.md) | A GMA 500 model for QEMU | The Linux driver on it; not with Windows |

## What is missing

- The SGX engine behind the kernel driver.
- The user-mode DLL that joins the DDI layer to that kernel driver, and the port of poulsback's
  Linux calls.
- A run of the DDI layer under the real `d3d9.dll`.

## Licences

Project files here are MIT. The QEMU patch is GPL-2.0-or-later and the SeaBIOS patch LGPL-3.0, as
the sources they change. Nine is MIT; its patch keeps the notices of the files it changes. No file
of the Windows SDK or WDK is included.
