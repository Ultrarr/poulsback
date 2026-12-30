# Update agent

Tests a Windows driver on a machine nobody stands at. The machine starts Linux by default. Linux
takes a job over SSH and starts Windows 7 once; a service there runs the job and restarts; Linux
hands the result back. After a blue screen Windows starts once more, only to collect the dump.

| File | Runs on | Purpose |
| --- | --- | --- |
| `setup.sh`, `vaio-job` | The poulsback USB stick | Take a job, start Windows, keep the last result |
| `windows/install.cmd`, `agent.c`, `guard.c` | Windows 7 | The service and the guard driver |
| `windows/armed.h` | A driver under test | One start for each permission |
| `vaio.sh` | The developer's computer | Send a job, wait, fetch the result |
| `jobs/` | | Four trial jobs |

## What ends a hang

1. Linux is the default, so every restart brings the machine back to the network.
2. A job has a time limit (its file `timeout`, in seconds; 600 without one).
3. `guard.sys` makes blue screen 0xE2 with argument 0x536 three minutes past the limit, also when
   another driver holds the processor. It cannot be cancelled: every job ends in a restart. A job
   does not run if the guard did not load (`no-guard`).
4. A driver that Windows loads at boot uses `armed.h`: it clears its permission on the disk before it
   touches the hardware, so the start after a crash passes without it.

Nothing here helps when Windows hangs before the service starts, when a processor stops with
interrupts off or when the bus locks up. The machine then needs its power button.

## Setup

`sh windows/build.sh` builds the service and the drivers. Copy `trial.sys`, `trial_crash.sys` and
`trial_freeze.sys` into `jobs/hello`, `jobs/crash` and `jobs/freeze`.

1. Install 32-bit Windows 7 on the internal disk and leave at least 2 GB unallocated.
2. On the stick, with `setup.sh` and `vaio-job` in one directory: `sudo sh setup.sh`.
3. `sudo vaio-job make-partition /dev/sdX` adds the exchange partition `VAIOJOB` in the free space.
   It keeps the old partition table under `/root`.
4. `sudo win-once` starts Windows. Copy the `windows` directory over and run `install.cmd` as
   administrator. It ends with `INSTALLED`.

The stick's password is public: keep the machine on a trusted network.

## Jobs

A job is a directory with `job.cmd` and what it needs. It runs as the system account, without a
desktop:

```sh
sh vaio.sh ADDRESS jobs/hello result
```

`result` holds `outcome`, the job's `log.txt`, the service's `agent.txt` and the dumps of a crash.

| `outcome` | Meaning |
| --- | --- |
| a number | Exit code of `job.cmd` |
| `timeout` | Past the time limit |
| `crash` | Windows restarted during the job |
| `no-guard` | The guard driver did not load |
| `windows-did-not-run-the-job` | Windows did not reach the service |
| `crash-without-dump-boot` | Windows did not reach the service after the crash |

## Check in a virtual machine

`windows7-check/scenario.sh` plays Linux's part on `exchange.img`, a raw second disk with one FAT32
partition `VAIOJOB` at 1 MiB. In Windows 7 `hello` ends with 0, `hang` with `timeout`, and `crash`
and `freeze` with a restart by Windows itself and a kernel dump (0xE2, arguments 0x535 and 0x536).
The Linux side was run in QEMU with the stick's image. The chain has not run on a real machine.
