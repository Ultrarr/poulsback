# Windows 7 port

Work towards a WDDM 1.1 driver for the Intel GMA 500 on 32-bit Windows 7, with Direct3D 9 from
Gallium Nine on poulsback's Gallium driver. Nothing here belongs to the product build: `make check`,
the kernel module and the packages do not use it.

| Directory | Contents | Checked |
| --- | --- | --- |
| [nine](nine/README.md) | Gallium Nine on the Mesa release poulsback uses, a layer for the Direct3D 9 driver interface (DDI) of Windows, and the user-mode driver DLL | Pictures and speed on a GMA 500 under Linux; the DDI layer and the DLL in Wine and Windows 7 with software rendering |
| [libdrm](libdrm/README.md) | The Linux calls of poulsback's Gallium driver, made of requests to the kernel driver | In Wine, against a stand-in kernel driver and against the SGX engine |
| [sgx](sgx/README.md) | The Linux driver's SGX engine for the Windows kernel driver | In Wine, on the registers of the GMA 500 model, with the user-mode driver |
| [include](include/poulsback_wddm.h) | What the kernel driver and the user-mode driver tell each other | Compiles for both |
| [miniport](miniport/README.md) | The display miniport: the desktop on the panel, copies on the CPU, jobs on the SGX | The Windows 7 desktop on the GMA 500 model, without the SGX; with it the user-mode driver's tests in Wine |
| [training-driver](training-driver/README.md) | A kernel driver that writes one line, and one that makes a blue screen | Windows 7 in a virtual machine |
| [update-agent](update-agent/README.md) | Runs jobs in Windows 7 from Linux without hands on the machine, dumps included | Windows 7 in a virtual machine |
| [gma500-qemu](gma500-qemu/README.md) | A GMA 500 model for QEMU | The Linux driver and the Windows 7 desktop on it |

## What is missing

- A run of the SGX engine in Windows, and with it a picture from the SGX.
- A run of the DLL under the real `d3d9.dll`.

## Licences

Project files here are MIT, except `sgx`, which is GPL-2.0-only as the Linux engine it compiles. The QEMU patch is GPL-2.0-or-later and the SeaBIOS patch LGPL-3.0, as
the sources they change. Nine is MIT; its patch keeps the notices of the files it changes. No file
of the Windows SDK or WDK is included.
