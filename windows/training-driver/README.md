# Training driver

Loads a kernel driver in 32-bit Windows 7, shows its messages and reads the dump of a blue screen.
Use a virtual machine with a snapshot.

`sh build.sh` makes `hello.sys`, which writes one line when it loads and one when it unloads,
`hello_crash.sys`, which makes blue screen 0xE2 as it loads, and their `.pdb` files. 32-bit
Windows 7 needs no signature for them.

1. As administrator, let debug messages through, then restart:

   ```bat
   reg add "HKLM\SYSTEM\CurrentControlSet\Control\Session Manager\Debug Print Filter" /v DEFAULT /t REG_DWORD /d 8 /f
   ```

2. Start DebugView (Sysinternals) as administrator with **Capture Kernel** on.
3. Load and unload the driver. The spaces after `type=`, `start=` and `binPath=` are needed:

   ```bat
   sc create hello type= kernel start= demand binPath= C:\drv\hello.sys
   sc start hello
   sc stop hello
   ```

4. Do the same with `hello_crash.sys`. After the restart open `C:\Windows\MEMORY.DMP` in WinDbg with
   the `.pdb` on the symbol path. `!analyze -v` should give code E2, first argument 535 and
   `hello_crash!DriverEntry` on the stack.

`start= demand` keeps Windows from loading the driver by itself, so the blue screen does not repeat.
