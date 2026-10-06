# Step by step: Linux 6.12.112 to BusyBox on one or four ET-Maxions

**Later clock audit:** these captures reproduce a successful boot, but their
3,733,333 Hz DT timebase is not a valid wall-clock calibration. Saved timing and
the RTL divider indicate an approximately 2.5x-fast Linux clock; about 9.33 MHz
is expected instead. The saved firmware's core target is also **1 GHz**, not
the 1.5 GHz suggested by a legacy macro name. See
[`ClockValidation.md`](ClockValidation.md) before benchmarking. The audit did not
change the live kernel, PLLs or DT property; the archived console lines are preserved.

## Scope and provenance

This is the **tested ET-SoC-1 dev card recipe**, not a generic RISC-V installation.
It assumes the existing Phase C linux-variant SP BL2, boot stub and PCIe driver.
The card already has that firmware; Linux itself is loaded into RAM, not flashed.
A blank card needs the separate firmware/PCIe bring-up in `MaxionBringup.md` first.

Commands below are instructions to reproduce the run. Terminal blocks marked
**captured** come from October 6, 2026, not a new boot performed while writing this
walkthrough. Compiler chatter and unrelated kernel messages are omitted from the
step excerpts; appendices A/B contain the complete captured UART boots, with only
CR characters, terminal escape sequences and trailing spaces removed. Original raw logs remain at
`/var/lib/shelley/work/logs/mxlinux-{smp-clean,single}/usb3.log`.

The saved single-CPU boot used an earlier build counter `#3`, while the clean
four-CPU rebuild is `#1`; those are kernel build counters, **not CPU counts**.
The commands below deliberately use the same SMP Image for both choices. Build
paths, timestamps, sizes, IRQ counts and throughput can vary on reproduction.
A small later `/init` formatting cleanup removes the extra `hart isa` lines seen
in the recorded logs; it does not change the boot procedure.

### Which machine is which?

| Name | Role | Where its output appears |
|---|---|---|
| `esperanto-flash` | Build/control machine; this working tree and USB UARTs | Local terminal |
| `esperanto-soc5` | PCIe host; `/dev/et0_mgmt`, BAR0, `et-maxion` | SSH output captured as `et-maxion.out` |
| `maxion` | Linux running on the card's four Maxion cores | PU UART1 = `/dev/ttyUSB3` on esperanto-flash, captured as `usb3.log` |

The SP console is ttyUSB1 and the Master Minion console is ttyUSB2. The Maxions
are **not** the PCIe host's x86 CPUs and are **not** the card's compute Minions.

## 0. Safety and working paths

**Exclusive card ownership is required.** The Linux RAM window
`[0x8600000000,0x8640000000)` is inside the host-managed allocator, not reserved.
OpenSBI also occupies firmware-update scratch, and this build's relocated DTB is
at `0x8006400000`, another host-managed address. Stop SDK workloads/allocators;
do not run OTA while Linux runs. The idle guard and `--exclusive` do not implement
an allocator carveout or a mutual-exclusion lock.

Do not use PMIC `off` or soft-poweroff the PCIe host. Ordinary Linux iterations
need neither PMIC commands nor a card reset. Do not open another console reader
on ttyUSB1, ttyUSB2 or ttyUSB3 while the capture wrapper owns those ports.

This lab recipe also assumes working root SSH access to esperanto-soc5 and the
existing site-specific guard: executable `mx-out/other-busy.sh`, `sqlite3`, readable
`/var/lib/shelley/shelley.db`, and its monitored conversation `cN6ANTW`. The guard is
not supplied by the et-platform repository. On another installation, establish
equivalent ownership coordination rather than bypassing the check. If preparing
a new build host, install the dependencies in step 1 before running this guard.

Run the following in **Bash on esperanto-flash**. Reuse the existing source/build
paths, or use new dedicated paths with the same layout. Never reset or clean the
et-platform worktree: it contains unrelated, uncommitted firmware patches.

```sh
set -euo pipefail
WORK=/var/lib/shelley/work
PLATFORM=$WORK/et-platform
DEV=$WORK/et-dev
MX=$PLATFORM/device-bootloaders/src/Maxion
DL=/tmp/mx/dl
BUILD=/tmp/mx/repro
OUT=$BUILD/out
mkdir -p "$WORK/logs" "$DL" "$OUT"
RUNLOG=$(mktemp -d "$WORK/logs/mxlinux-replay.XXXXXX")
export ET_MX_GUARD="$WORK/mx-out/other-busy.sh"

git -C "$PLATFORM" merge-base --is-ancestor 9e5d002 HEAD || exit 1
echo 'platform features present'
git -C "$DEV" merge-base --is-ancestor c7d74c3 HEAD || exit 1
echo 'host tools present'
"$DEV/bin/et-mxrun" --check-guard
```

The first two checks are silent unless successful, then print the two messages.
A **captured** successful guard line was:

```text
guard: IDLE last_msg=685 type=agent eot=1 age=44773s procs=[]
```

If the guard says BUSY or fails, stop. IDLE only covers what this guard observes;
coordinate exclusive host-memory use separately. Avoid simultaneous DM clients
(`/dev/et0_mgmt` is single-open), including continuous PVT logging during commands.

### Existing firmware prerequisite

The linux-variant BL2 initializes Maxion clocks/L2, installs the SRAM boot stub and
implements `DM_CMD_MAXION_CTL` (75). The resident firmware image is
`flash-maxion-opensbi3.bin`, whose START path also restores UART1 to 115200.
An earlier **cold boot's SP-console capture** showed:

```text
load_firmware: Loaded MAXION_BL1 firmware.
MAXION: MAXION_BL1 image loaded, entry 0x8004200000
MAXION has booted!
MAXION: hart stage [0..3] = 3 3 3 3 (1=alive 2=banner 3=jumped)
```

That is **not** repeated during each Linux run.

**Before the first DM command:** if the card has actually been reset since the
last host initialization, run `ssh root@esperanto-soc5 et-host-up` under the
idle/exclusive conditions. This must precede even `et-maxion status`. Do not reset
or re-enumerate a working card just to follow this recipe.

The Phase D `et-maxion` tool is already installed on soc5. If provisioning a host
that still has the older single-image tool, deploy this repository's version first:

```sh
"$DEV/bin/et-mxrun" --check-guard
scp "$DEV/host/et-maxion" root@esperanto-soc5:/usr/local/bin/et-maxion
ssh -o BatchMode=yes root@esperanto-soc5 'chmod +x /usr/local/bin/et-maxion'
```

This copies a host script, not device firmware; `chmod` is silent on success.
Now check host connectivity under the idle/exclusive conditions:

```sh
"$DEV/bin/et-mxrun" --check-guard
ssh -o BatchMode=yes root@esperanto-soc5 \
    'ls /dev/et0_mgmt /dev/et0_ops; et-maxion status'
```

`ls` must show both nodes; the status should return successfully. This is a
**captured** status excerpt from the successful staged-hello restoration:

```text
status=0 latency=400997 us  rm_max_warm=0xf1 (uncore 1, cores[0..3] 1111, debug 0)  rm_max_cold=0x1  mtime=0x5d3ffdb51
params: entry=0x8004200000 hartmask=0xf flags=0x0
stub:   magic=0xdeadbeef stage[0..3]= jumped jumped jumped jumped  hartid= 0x0 0x1 0x2 0x3  debug-mode exit= dret dret dret dret
```

## 1. Check the build tools

On an unprepared Ubuntu build host, install the dependencies (this step was
already complete for the captured builds):

```sh
sudo apt-get update
sudo apt-get install build-essential gcc-riscv64-linux-gnu binutils-riscv64-linux-gnu \
    bison flex libssl-dev libelf-dev bc device-tree-compiler python3 python3-serial \
    git patch curl xz-utils cpio sqlite3
```

Package-manager output is machine-dependent; it is not presented as a captured
installation transcript here. Verify:

```sh
riscv64-linux-gnu-gcc --version | head -1
dtc --version
python3 -c 'import serial; print("pyserial", serial.__version__)'
```

**Observed local output:**

```text
riscv64-linux-gnu-gcc (Ubuntu 11.4.0-1ubuntu1~22.04) 11.4.0
Version: DTC 1.6.1
pyserial 3.5
```

Use the **Linux** cross-toolchain. The `/opt/et` bare-metal linker does not support
the PIEs required by this OpenSBI build.

## 2. Obtain and verify the pinned source inputs

The verified downloads already exist at `$DL/linux.tar.xz` and `$DL/bb.deb` on
this host. For a fresh setup, their original download locations are:

```sh
[ -f "$DL/linux.tar.xz" ] || curl -fL \
  https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-6.12.112.tar.xz \
  -o "$DL/linux.tar.xz"
[ -f "$DL/bb.deb" ] || curl -fL \
  https://deb.debian.org/debian/pool/main/b/busybox/busybox-static_1.37.0-6+b9_riscv64.deb \
  -o "$DL/bb.deb"

printf '%s  %s\n' \
  164dc9d1f6c93c61a15e1f071c48379b467f2b17c469cce7223471968208ed03 "$DL/linux.tar.xz" \
  4add476d2b185c5b487c285b38d790f0881a7e4a8e2ddde835f917e770eb8633 "$DL/bb.deb" \
  | sha256sum -c -
```

Download progress is not retained; the content hashes are the checkpoint. The
verified files yield:

```text
/tmp/mx/dl/linux.tar.xz: OK
/tmp/mx/dl/bb.deb: OK
```

If a package has moved off a mirror, use the saved verified copy rather than
silently substituting another version.

Extract into dedicated directories; the existence checks avoid overlaying a
fresh tarball onto an already patched source tree:

```sh
if [ ! -d "$BUILD/linux" ]; then
    mkdir -p "$BUILD/linux"
    tar -xJf "$DL/linux.tar.xz" -C "$BUILD/linux" --strip-components=1
fi
if [ ! -f "$DL/bb/usr/bin/busybox" ]; then
    dpkg-deb -x "$DL/bb.deb" "$DL/bb"
fi
printf '%s  %s\n' \
  659d3048d0849dcd03308ece5214c896f657dde1c76ab7a30e9727e3ed8d309b \
  "$DL/bb/usr/bin/busybox" | sha256sum -c -
file "$DL/bb/usr/bin/busybox"
```

The archive extraction is silent on success. **Do not install this RISC-V .deb
on the build host**; only extract its static executable. Observed file type:

```text
/tmp/mx/dl/bb/usr/bin/busybox: ELF 64-bit LSB executable, UCB RISC-V, RVC, double-float ABI, version 1 (GNU/Linux), statically linked, BuildID[sha1]=04180e1da9127c815db83433e5c951e9236ec93c, for GNU/Linux 4.15.0, stripped
```

Prepare the exact OpenSBI revision. `/tmp/opensbi` is already a clone here; the
archive export excludes its uncommitted optional debugging patches:

```sh
SBI_REV=6ad246a1494807ee91e36ffcf60e4c30bb309d45
if [ ! -d /tmp/opensbi ]; then
    git clone https://github.com/riscv-software-src/opensbi.git /tmp/opensbi
fi
git -C /tmp/opensbi cat-file -e "$SBI_REV^{commit}" || \
    git -C /tmp/opensbi fetch origin "$SBI_REV"
git -C /tmp/opensbi rev-parse "$SBI_REV^{commit}"
if [ ! -d "$BUILD/opensbi" ]; then
    mkdir -p "$BUILD/opensbi"
    git -C /tmp/opensbi archive "$SBI_REV" | tar -x -C "$BUILD/opensbi"
fi
```

Revision checkpoint:

```text
6ad246a1494807ee91e36ffcf60e4c30bb309d45
```

No optional progress-marker patch is needed for the clean four-core boot.

## 3. Build the Linux Image

```sh
"$MX/linux/build-linux.sh" "$BUILD/linux" "$BUILD/linux-build" \
    2>&1 | tee "$RUNLOG/build-linux.log"
```

The script applies two required patches, merges `etsoc1-maxion.config` over the
RISC-V defconfig, validates the resolved settings, and builds an **uncompressed
raw Image**, not an ELF to pass to the bootloader.

**Captured build output, beginning/end excerpts:**

```text
patching file drivers/irqchip/irq-sifive-plic.c
patching file arch/riscv/Kconfig.errata
patching file arch/riscv/kernel/entry.S
[compiler progress omitted]
  NM      System.map
  SORTTAB vmlinux
  OBJCOPY arch/riscv/boot/Image
  Kernel: arch/riscv/boot/Image is ready
make[1]: Leaving directory '/tmp/mx/repro/linux-build'
make: Leaving directory '/tmp/mx/repro/linux'
-rwxr-xr-x 1 shelley shelley 17669120 Oct  6 09:48 /tmp/mx/repro/linux-build/arch/riscv/boot/Image
Image: raw kernel, load 2 MiB aligned inside the memory node of etsoc1-maxion-linux.dts, entry = load address
```

Key choices: `CONFIG_SMP=y`, `CONFIG_NR_CPUS=4`, initrd/devtmpfs support,
`SERIAL_8250_DW`, SBI early console and optional HVC fallback. The patches:

* Preserve shared PLIC priorities so Maxion boot does not rewrite SP/MM sources.
* Fix Maxion `stval` sign extension at trap entry. Without it the first vmalloc
  stack page fault looked like a user address and `copy_process` Oopsed.

This is a dedicated Maxion kernel, not a portable or isolation-hardened image.

## 4. Build OpenSBI fw_jump and the recovery hello

```sh
"$MX/opensbi/build-opensbi.sh" "$BUILD/opensbi" "$OUT" \
    2>&1 | tee "$RUNLOG/build-opensbi.log"
```

The script applies the PLIC-priority and Maxion `mtval` fixes. It builds:

* `fw_jump.bin`: M-mode runtime for Linux, no embedded DTB, entry/load
  `0x8004200000`, fixed Linux entry `0x8600200000`.
* `fw_payload.bin`: OpenSBI with the tiny S-mode hello and its embedded DTB;
  retain this as the tested recovery payload.

**Captured build output, final excerpt:**

```text
make: Leaving directory '/tmp/mx/repro/opensbi'
-rwxr-xr-x 1 shelley shelley  279048 Oct  6 09:48 /tmp/mx/repro/out/fw_jump.bin
-rwxr-xr-x 1 shelley shelley  528952 Oct  6 09:48 /tmp/mx/repro/out/fw_payload.bin
-rwxr-xr-x 1 shelley shelley 2567224 Oct  6 09:48 /tmp/mx/repro/out/fw_payload.elf
fw_payload.bin: load at 0x8004200000, entry 0x8004200000 (hello payload, embedded DTB)
fw_jump.bin:    load at 0x8004200000, entry 0x8004200000, a1 = DTB, jumps to 0x8600200000 (Linux Image)
EEFH (MAXION_BL1 flash region) image: et-dev/bin/et-mkimage maxion /tmp/mx/repro/out/fw_payload.elf /tmp/mx/repro/out/maxion_bl1.img
```

**DTB relocation detail:** this revision's generic platform defines
`FW_JUMP_FDT_OFFSET=0x2200000`. `build-opensbi.sh` does not override it. Therefore
OpenSBI reads the host-staged DTB at `0x860f000000`, copies it to
`0x8004200000 + 0x02200000 = 0x8006400000`, applies fixups, and passes the copied
tree to Linux. This is confirmed by `Domain0 Next Arg1` in the real console log.
The entry and source-DTB addresses in the host START command are not changed.

## 5. Make the BusyBox initramfs

```sh
"$MX/linux/build-initramfs.sh" "$DL/bb/usr/bin/busybox" \
    "$OUT/initramfs.cpio" "$BUILD/linux-build"
stat -c '%n: %s bytes' "$BUILD/linux-build/arch/riscv/boot/Image" \
    "$OUT/fw_jump.bin" "$OUT/fw_payload.bin" "$OUT/initramfs.cpio"
```

**Observed artifact sizes for the recorded build:**

```text
/tmp/mx/repro/linux-build/arch/riscv/boot/Image: 17669120 bytes
/tmp/mx/repro/out/fw_jump.bin: 279048 bytes
/tmp/mx/repro/out/fw_payload.bin: 528952 bytes
/tmp/mx/repro/out/initramfs.cpio: 1617920 bytes
```

`gen_init_cpio` packages the static RISC-V BusyBox, `/bin/sh`, `/init`, device nodes
and mountpoint directories. No root privileges are needed to create the archive.
`/init` mounts proc/sysfs/devtmpfs, installs BusyBox applet links, prints diagnostics,
runs CPU-pinned loops, then `exec`s `setsid cttyhack sh -l`. There is no disk rootfs,
network boot, systemd or login service in this experiment.

Optional local-only checks, before touching the card:

```sh
python3 -B "$MX/linux/test-dts.py"
python3 -B -m unittest discover -s "$DEV/tests"
```

**Observed summaries:** 2 DT tests and 15 host-tool tests pass. These are local
regression tests, not substitutes for the hardware boot that follows.

## 6. Boot all four CPUs

Wait until the guard is IDLE and the card is exclusively available, then run:

```sh
"$DEV/bin/et-mxlinux" --exclusive \
    --kernel "$BUILD/linux-build/arch/riscv/boot/Image" \
    --opensbi "$OUT/fw_jump.bin" --initrd "$OUT/initramfs.cpio" \
    --harts 0xf --secs 30 --logdir "$RUNLOG/smp" \
    --bootargs 'earlycon=sbi console=ttyS0,115200n8 no4lvl' \
    2>&1 | tee "$RUNLOG/smp-wrapper.log"
```

The captured clean run used a 20-second capture; 30 seconds gives more observation
time. Capture duration is **not** a Linux runtime limit: Linux keeps running after
the wrapper returns.

### 6a. Controller generates the DTB

The launcher fills in the initramfs range and kernel command line, then copies
Image, firmware, DTB and initramfs to soc5 using `scp -q`. Successful scp steps are
quiet. Initial **captured controller output**:

```text
WARNING: EXCLUSIVE card use required; Linux high RAM is NOT reserved. No SDK workloads or OTA until Linux testing ends.
guard: IDLE last_msg=685 type=agent eot=1 age=44773s procs=[]
DTB: bootargs = "earlycon=sbi console=ttyS0,115200n8 no4lvl"; linux,initrd-start = <0x86 0x10000000>; linux,initrd-end = <0x86 0x1018b000>; reg = <0x86 0x00 0x00 0x40000000>;
```

`no4lvl` selects the tested Sv39 path. `earlycon=sbi` provides the early boot output;
`console=ttyS0,115200n8` hands normal console ownership to Linux's UART driver.
Do **not** also open hvc0: it uses the same UART through OpenSBI and can steal RX
characters or conflict with ttyS0 configuration.

### 6b. PCIe host stops, stages, verifies and starts

The wrapper starts ttyUSB1/2/3 capture **before** launching the SSH command. On
soc5, the effective command is:

```sh
et-maxion boot /root/mx/fw_jump.bin \
    /root/mx/Image@0x8600200000 \
    /root/mx/linux.dtb@0x860f000000 \
    /root/mx/initramfs.cpio@0x8610000000 \
    --dtb 0x860f000000 --harts 0xf --settle 2000
```

This is an explanation of what the wrapper runs, **not an additional command to
run in parallel**. STOP holds the Maxions in warm reset and evicts their I/O-shire
L2 before any host write. The host stages through BAR0, verifies through read-back,
then START installs the SRAM stub/parameters, restores UART1 and releases the cores.

**Captured host output** (SSH login warning banner omitted):

```text
stopped (rm_max_warm=0x1), staging 4 image(s)
wrote fw_jump.bin: 279048 bytes at 0x8004200000..0x8004244208, read back and verified (15 MB/s)
wrote Image: 17669120 bytes at 0x8600200000..0x86012d9c00, read back and verified (11 MB/s)
wrote linux.dtb: 2993 bytes at 0x860f000000..0x860f000bb1, read back and verified (10 MB/s)
wrote initramfs.cpio: 1617920 bytes at 0x8610000000..0x861018b000, read back and verified (11 MB/s)
started entry=0x8004200000 dtb=0x860f000000 harts=0xf flags=0x0, settled 2000 ms
status=0 latency=800872 us  rm_max_warm=0xf1 (uncore 1, cores[0..3] 1111, debug 0)  rm_max_cold=0x1  mtime=0x489136f1f
params: entry=0x8004200000 hartmask=0xf flags=0x0
stub:   magic=0xdeadbeef stage[0..3]= jumped jumped jumped jumped  hartid= 0x0 0x1 0x2 0x3  debug-mode exit= dret dret dret dret
cpu:    misa=0x800000000014112d (rv64acdfimsu) mvendorid=0x5e5 marchid=0x8000000000000002 mimpid=0x1 mtime@stub=0x488a1711d
probe:  value=0x4942534f0800006f amoadd=0x800006f lr/sc=0x800006f
```

The host response is a snapshot, not proof of Linux readiness. `status=0` means
the DM operation completed; success is the kernel reaching `/init` and the shell.
`jumped` and `dret` show that all four boot stubs left reset/debug mode and entered
OpenSBI, not that Linux necessarily brought all four CPUs online.

### Memory layout

| Object | Device physical address | Owner/use |
|---|---|---|
| SRAM boot stub | `0x00010000` | Installed by SP BL2 |
| OpenSBI entry and binary | `0x8004200000` | M-mode, in update scratch |
| Relocated DTB passed to Linux | `0x8006400000` | OpenSBI's generic fw_jump default; host-managed memory |
| Linux RAM, 1 GiB | `0x8600000000 .. 0x863fffffff` | Exclusive test window, not host-reserved |
| Raw Image / Linux entry | `0x8600200000` | 2 MiB-aligned |
| Host-staged source DTB | `0x860f000000` | Input to OpenSBI |
| Initramfs | `0x8610000000` | End derived from archive byte length |

These are addresses in the **device** address space, not host virtual addresses.
The helper translates them into BAR0 offsets; BAR0+0 maps device `0x8004001000`.

### 6c. The Maxion SRAM boot stub runs

**Captured ttyUSB3 output:**

```text
[MAXION] boot stub, hart 0000000000000000 misa=800000000014112d mvendorid=00000000000005e5 marchid=8000000000000002 mimpid=0000000000000001 mtime=0000000488a33f54
[MAXION] probe [0000008004200000] = 4942534f0800006f
[MAXION] jumping to 0000008004200000
```

The stub reads the boot parameters, exits the debug mode in which each core
resets, and enters OpenSBI in M-mode with `a0=hartid`, `a1=source DTB`.

### 6d. OpenSBI initializes M-mode services and enters S-mode

**Captured console excerpts:**

```text
OpenSBI v1.9
Platform Name               : Esperanto ET-SoC-1 (Maxion)
Platform HART Count         : 4
Platform IPI Device         : aclint-mswi
Platform Timer Device       : aclint-mtimer @ 3733333Hz
Platform Console Device     : uart8250
Platform HSM Device         : ---
Firmware Base               : 0x8004200000
Firmware Size               : 365 KB
Runtime SBI Version         : 3.0
Standard SBI Extensions     : ipi,pmu,sse,hsm,rfnc,fwft,time,base,legacy,dbcn,dbtr
Domain0 HARTs               : 0x0*,0x1*,0x2*,0x3*
Domain0 Next Address        : 0x0000008600200000
Domain0 Next Arg1           : 0x0000008006400000
Domain0 Next Mode           : S-mode
Boot HART ID                : 0
```

Hart 0 is the cold-boot hart selected by the DT. OpenSBI supplies timer, IPI,
remote-fence and HSM calls, with secondaries initially waiting in HSM. The
`Platform HSM Device : ---` line does not mean the HSM extension is absent;
software HSM is listed among the standard SBI extensions and Linux detects it.
The actual Linux jump is to `0x8600200000` in S-mode with the relocated DTB in `a1`.

### 6e. Linux sets up paging, memory, timers and SMP

**Captured console excerpts, unrelated initialization messages omitted:**

```text
[    0.000000] Linux version 6.12.112-etsoc1-maxion (shelley@esperanto-flash) (riscv64-linux-gnu-gcc (Ubuntu 11.4.0-1ubuntu1~22.04) 11.4.0, GNU ld (GNU Binutils for Ubuntu) 2.38) #1 SMP Tue Oct  6 09:48:28 PDT 2026
[    0.000000] Machine model: Esperanto ET-SoC-1 (Maxion)
[    0.000000] SBI specification v3.0 detected
[    0.000000] SBI TIME extension detected
[    0.000000] SBI IPI extension detected
[    0.000000] SBI RFENCE extension detected
[    0.000000] SBI DBCN extension detected
[    0.000000] earlycon: sbi0 at I/O port 0x0 (options '')
[    0.000000] Disabled 4-level and 5-level paging
[    0.000000] OF: reserved mem: 0x0000008004200000..0x000000800423ffff (256 KiB) nomap non-reusable mmode_resv1@80,4200000
[    0.000000] OF: reserved mem: 0x0000008004240000..0x000000800425ffff (128 KiB) nomap non-reusable mmode_resv0@80,4240000
[    0.000000]   Normal   [mem 0x0000008600000000-0x000000863fffffff]
[    0.000000] SBI HSM extension detected
[    0.000000] Kernel command line: earlycon=sbi console=ttyS0,115200n8 no4lvl
[    0.000000] riscv: providing IPIs using SBI IPI extension
[    0.000009] sched_clock: 64 bits at 3733kHz, resolution 267ns, wraps every 4398046511024ns
[    0.202967] smp: Bringing up secondary CPUs ...
[    0.225617] smp: Brought up 1 node, 4 CPUs
[    0.239457] Memory: 990236K/1048576K available (7269K kernel code, 4779K rwdata, 2048K rodata, 2235K init, 452K bss, 54676K reserved, 0K cma-reserved)
```

The Linux memory node contains the high 1 GiB window, not the huge physical gap
between firmware and Linux. OpenSBI supplies reserved-memory records for its
PMP-protected firmware. Linux enables Sv39, establishes its timer/IPI services,
and starts the additional CPUs through SBI HSM.

### 6f. Linux takes over UART1 and unpacks the initramfs

**Captured console excerpts:**

```text
[    0.923583] Unpacking initramfs...
[    0.965270] Freeing initrd memory: 1580K
[    1.302649] riscv-plic: interrupt-controller@10000000: mapped 41 interrupts with 4 handlers for 8 contexts.
[    1.679026] 12007000.serial: ttyS0 at MMIO 0x12007000 (irq = 12, base_baud = 1562500) is a 16550A
[    1.701299] printk: legacy console [ttyS0] enabled
[    1.701299] printk: legacy console [ttyS0] enabled
[    1.725183] printk: legacy bootconsole [sbi0] disabled
[    1.725183] printk: legacy bootconsole [sbi0] disabled
[    2.103196] Freeing unused kernel image (initmem) memory: 2232K
[    2.118415] Run /init as init process
```

The corrected DT lists PLIC register contexts **S0,M0,S1,M1,S2,M2,S3,M3**. The
logical target IDs in the register headers have a different ordering, which caused
the earlier failed interrupt tests. UART1 is hardware source **15**; Linux assigned
it virtual IRQ **12** in this kernel. Duplicate console-transition lines are normal
for this capture's early-console handoff, not two kernels booting.

### 6g. BusyBox `/init` runs and the root shell appears

**Captured userspace output:**

```text
=== Linux on the ET-SoC-1 Maxion cores ===
Linux maxion 6.12.112-etsoc1-maxion #1 SMP Tue Oct  6 09:48:28 PDT 2026 riscv64 GNU/Linux
--- cpus:
processor	: 0
hart		: 0
mmu		: sv39
hart isa	: rv64imafdc_zicntr_zicsr_zifencei_zca_zcd
processor	: 1
hart		: 1
mmu		: sv39
hart isa	: rv64imafdc_zicntr_zicsr_zifencei_zca_zcd
processor	: 2
hart		: 2
mmu		: sv39
hart isa	: rv64imafdc_zicntr_zicsr_zifencei_zca_zcd
processor	: 3
hart		: 3
mmu		: sv39
hart isa	: rv64imafdc_zicntr_zicsr_zifencei_zca_zcd
--- memory:
              total        used        free      shared  buff/cache   available
Mem:            974          20         952           2           2         946
Swap:             0           0           0
--- interrupts:
           CPU0       CPU1       CPU2       CPU3
 10:        169        115        245        308  RISC-V INTC   5 Edge      riscv-timer
 12:          4          0          0          0  SiFive PLIC  15 Edge      ttyS0
IPI0:         6         23          5         12  Rescheduling interrupts
IPI1:       138         30        584        587  Function call interrupts
IPI2:         0          0          0          0  CPU stop interrupts
IPI3:         0          0          0          0  CPU stop (for crash dump) interrupts
IPI4:         0          0          0          0  IRQ work interrupts
IPI5:         0          0          0          0  Timer broadcast interrupts
IPI6:         0          0          0          0  CPU backtrace interrupts
IPI7:         0          0          0          0  KGDB roundup interrupts
--- cmdline: earlycon=sbi console=ttyS0,115200n8 no4lvl
--- CPU-affinity smoke test (not a stress test)
loop PASS, Cpus_allowed_list:	0
loop PASS, Cpus_allowed_list:	1
loop PASS, Cpus_allowed_list:	2
loop PASS, Cpus_allowed_list:	3
--- uptime: 4.94 s
Shell on /dev/console. Do not open hvc0 and ttyS0 together: they share UART1.


BusyBox v1.37.0 (Debian 1:1.37.0-6+b9) built-in shell (ash)
Enter 'help' for a list of built-in commands.

~ #
```

This is the target Linux console. The shell is root with no authentication, intended
only for local bring-up. It is not an SSH session on esperanto-soc5.

## 7. Interact with Linux and verify the four-CPU result

Wait for `et-mxlinux` to finish capturing before opening the same serial port:

```sh
"$DEV/bin/et-mxsh" -t 3 'nproc; cat /sys/devices/system/cpu/online; grep ttyS0 /proc/interrupts'
"$DEV/bin/et-mxsh" -i
```

**Captured command result** (terminal control sequences removed):

```text
~ # nproc; cat /sys/devices/system/cpu/online; grep ttyS0 /proc/interrupts
4
0-3
 12:         63          0          0          0  SiFive PLIC  15 Edge      ttyS0
```

Ctrl-] exits the interactive relay **without stopping Linux**. The noninteractive
`-t` is the host's response-reading limit, not a target command execution timeout.
If a command takes longer, increase it so output is not left behind for the next
command. Do not use `et-mxsh` concurrently with `et-mxrun` or another ttyUSB3 reader.

### Optional: route the UART IRQ to every CPU

On the **Maxion Linux shell**, first discover the virtual IRQ:

```sh
IRQ=$(awk '/ttyS0/ {gsub(":", "", $1); print $1; exit}' /proc/interrupts)
echo "$IRQ"                         # 12 in the recorded build
```

Then send these as separate interactive commands (serial input generates IRQs):

```sh
echo 2 > /proc/irq/$IRQ/smp_affinity
grep ttyS0 /proc/interrupts; echo 4 > /proc/irq/$IRQ/smp_affinity
grep ttyS0 /proc/interrupts; echo 8 > /proc/irq/$IRQ/smp_affinity
grep ttyS0 /proc/interrupts; echo 1 > /proc/irq/$IRQ/smp_affinity
grep ttyS0 /proc/interrupts
```

**Captured counters**, columns CPU0/CPU1/CPU2/CPU3:

```text
 12:        103         11          0          0  SiFive PLIC  15 Edge      ttyS0
 12:        103         12         25          0  SiFive PLIC  15 Edge      ttyS0
 12:        103         12         26         11  SiFive PLIC  15 Edge      ttyS0
 12:        121         12         26         12  SiFive PLIC  15 Edge      ttyS0
```

### Optional: CPU3 hotplug

```sh
echo 0 > /sys/devices/system/cpu/cpu3/online
cat /sys/devices/system/cpu/online
echo 1 > /sys/devices/system/cpu/cpu3/online
cat /sys/devices/system/cpu/online
```

**Captured output:**

```text
[ 1159.623411] CPU3: off
0-2
0-3
```

### Optional: RAM data read by each CPU

```sh
dd if=/dev/urandom of=/tmp/ramcheck bs=1M count=64
md5sum /tmp/ramcheck
for c in 0 1 2 3; do taskset -c "$c" md5sum /tmp/ramcheck; done
```

**Captured results:**

```text
64+0 records in
64+0 records out
cac5be9acb7d689ce4db8d3b6b07d3f0  /tmp/ramcheck
cac5be9acb7d689ce4db8d3b6b07d3f0  /tmp/ramcheck
cac5be9acb7d689ce4db8d3b6b07d3f0  /tmp/ramcheck
cac5be9acb7d689ce4db8d3b6b07d3f0  /tmp/ramcheck
cac5be9acb7d689ce4db8d3b6b07d3f0  /tmp/ramcheck
```

Your random data's hash will differ; all five hashes within your run must agree.
This is a smoke test, not a proof of all SMP/coherency corner cases.

## 8. Boot Linux with one CPU instead

Exit the interactive relay (Ctrl-]), retain exclusive card ownership and run on
**esperanto-flash**:

```sh
"$DEV/bin/et-mxlinux" --exclusive \
    --kernel "$BUILD/linux-build/arch/riscv/boot/Image" \
    --opensbi "$OUT/fw_jump.bin" --initrd "$OUT/initramfs.cpio" \
    --harts 0xf --secs 30 --logdir "$RUNLOG/single" \
    --bootargs 'earlycon=sbi console=ttyS0,115200n8 no4lvl maxcpus=1' \
    2>&1 | tee "$RUNLOG/single-wrapper.log"
```

Only the Linux command line changes; no new UP kernel is needed. Keep the firmware
hart mask at `0xf`: all four harts can enter OpenSBI, while `maxcpus=1` restricts the
initial Linux online set. Do not confuse that mask with the desired Linux CPU count.

**Captured host staging excerpt** from the one-CPU run:

```text
stopped (rm_max_warm=0x1), staging 4 image(s)
wrote linux.dtb: 3005 bytes at 0x860f000000..0x860f000bbd, read back and verified (15 MB/s)
started entry=0x8004200000 dtb=0x860f000000 harts=0xf flags=0x0, settled 2000 ms
stub:   magic=0xdeadbeef stage[0..3]= jumped jumped jumped jumped  hartid= 0x0 0x1 0x2 0x3  debug-mode exit= dret dret dret dret
```

**Captured Linux/user output excerpts:**

```text
[    0.000000] Kernel command line: earlycon=sbi console=ttyS0,115200n8 no4lvl maxcpus=1
[    0.214179] smp: Brought up 1 node, 1 CPU
[    1.996993] Run /init as init process
Linux maxion 6.12.112-etsoc1-maxion #3 SMP Tue Oct  6 08:54:08 PDT 2026 riscv64 GNU/Linux
--- cmdline: earlycon=sbi console=ttyS0,115200n8 no4lvl maxcpus=1
loop PASS, Cpus_allowed_list:	0
--- uptime: 2.56 s
BusyBox v1.37.0 (Debian 1:1.37.0-6+b9) built-in shell (ash)
~ #
```

After the wrapper exits:

```sh
"$DEV/bin/et-mxsh" -t 3 'nproc; cat /sys/devices/system/cpu/online; grep ttyS0 /proc/interrupts'
```

**Captured output:**

```text
~ # nproc; cat /sys/devices/system/cpu/online; grep ttyS0 /proc/interrupts
1
0
 12:         77  SiFive PLIC  15 Edge      ttyS0
```

The banner still says `SMP` because this is the SMP-capable kernel. Re-run step 6
without `maxcpus=1` to return to a four-CPU boot.

## 9. End the experiment safely

Exit `et-mxsh -i` with Ctrl-] first, releasing ttyUSB3. Run the following commands
on **esperanto-flash**, not in the Maxion shell. Do not resume SDK allocations
while Linux is still running. Replace it with the small hello payload through
the tested BAR0 route:

```sh
"$DEV/bin/et-mxrun" --check-guard
scp "$OUT/fw_payload.bin" root@esperanto-soc5:/root/mx/fw_payload-clean.bin
ET_MX_HEAD=100 "$DEV/bin/et-mxrun" "$RUNLOG/restore" 15 \
    boot /root/mx/fw_payload-clean.bin --harts 0xf
```

**Captured Maxion output, tail:**

```text
Hello from S-mode on the ET-SoC-1 Maxion (SBI legacy console)
Hello again via SBI DBCN.
sbi_hart_start(hart 1
hello from secondary hart 1
) rc=0
sbi_hart_start(hart 2
hello from secondary hart 2
) rc=0
sbi_hart_start(hart 3
hello from secondary hart 3
) rc=0
All done, parking.
```

Only then verify the original host/MM path:

```sh
"$DEV/bin/et-mxrun" --check-guard
ssh -o BatchMode=yes root@esperanto-soc5 \
    'et-pvt-top -1 -t; timeout 300 et-sdk-test it_test_code_loading'
```

**Captured output excerpt** (temperature rows omitted):

```text
Minion shire temperatures (C): cur lo/hi   fault_mask=0x0  latency 38 us
===== it_test_code_loading
[       OK ] TestCodeLoading.LoadKernel (187 ms)
[       OK ] TestCodeLoading.KernelWithBss (187 ms)
[       OK ] TestCodeLoading.MultipleLoads (214 ms)
[  PASSED  ] 3 tests.
```

**Do not substitute `et-maxion start --entry 0` as this recovery step.** One warm
flash reload after Linux returned DM success but trapped early in OpenSBI at
`0x80042003f6`; its cause remains unestablished. Restaging the complete hello binary
works and is the recipe above. There was no need to reflash or power-cycle the card.

## 10. What to inspect if a run diverges

* No `stopped`/`started` response: check the required BL2, single-open DM device,
  guard, and host initialization following any reset. Do not infer success from
  the SSH connection alone.
* No stub banner or NUL output: verify ttyUSB3/115200 and use the BL2 with UART
  reinitialization on START. Do not have two serial readers or two target UART drivers.
* OpenSBI next address must be `0x8600200000`; this build's next Arg1 is
  `0x8006400000`, not the high source-DTB address. Changing Image load address alone
  will not change the compiled `FW_JUMP_ADDR`.
* Kernel Oops with a malformed high address: confirm the dedicated Maxion stval
  patch/config and matching OpenSBI mtval patch. These are bring-up workarounds,
  not complete protection against all known CPU errata.
* Kernel messages print but userspace tty hangs: confirm PLIC **register** context
  order S0,M0,...,S3,M3 and that hvc0 is not competing with ttyS0.
* `Run /init` without a shell: inspect the cpio and `/init`, the static RISC-V
  BusyBox file, and `linux,initrd-start/end`. The launcher fills the end from the
  actual file length; do not hardcode the reference size after changing the archive.

Expected limitations in these recorded logs: `efi: UEFI not found`, slow emulated
unaligned accesses, unsupported hypervisor/CPPC, and failed SWIOTLB/GFP_DMA32
allocations (no Linux RAM below 4 GiB). The warnings did not prevent this console
bring-up. They are **not** a basis for claiming working peripheral DMA, storage,
networking, Sv48, production isolation or long-running SMP reliability.

The raw console/host files are the evidence. `sp.log` and `minion.log` can be empty
on these warm starts: the SP runtime log is normally in its DM trace buffer. That
is not itself a failure.

## Appendix A — complete recorded four-CPU UART boot

Source: `/var/lib/shelley/work/logs/mxlinux-smp-clean/usb3.log`.
Only CR, terminal escape sequences and trailing spaces removed; no kernel lines omitted.

```text
[MAXION] boot stub, hart 0000000000000000 misa=800000000014112d mvendorid=00000000000005e5 marchid=8000000000000002 mimpid=0000000000000001 mtime=0000000488a33f54
[MAXION] probe [0000008004200000] = 4942534f0800006f
[MAXION] jumping to 0000008004200000

OpenSBI v1.9
   ____                    _____ ____ _____
  / __ \                  / ____|  _ \_   _|
 | |  | |_ __   ___ _ __ | (___ | |_) || |
 | |  | | '_ \ / _ \ '_ \ \___ \|  _ < | |
 | |__| | |_) |  __/ | | |____) | |_) || |_
  \____/| .__/ \___|_| |_|_____/|____/_____|
        | |
        |_|

Platform Name               : Esperanto ET-SoC-1 (Maxion)
Platform Features           : medeleg
Platform HART Count         : 4
Platform HART Protection    : pmp
Platform IPI Device         : aclint-mswi
Platform Timer Device       : aclint-mtimer @ 3733333Hz
Platform Console Device     : uart8250
Platform HSM Device         : ---
Platform PMU Device         : ---
Platform Reboot Device      : ---
Platform Shutdown Device    : ---
Platform Suspend Device     : ---
Platform CPPC Device        : ---
Firmware Base               : 0x8004200000
Firmware Size               : 365 KB
Firmware RW Offset          : 0x40000
Firmware RW Size            : 109 KB
Firmware Heap Offset        : 0x4f000
Firmware Heap Size          : 49 KB (total), 0 KB (reserved), 13 KB (used), 34 KB (free)
Firmware Scratch Size       : 4096 B (total), 504 B (used), 3592 B (free)
Runtime SBI Version         : 3.0
Standard SBI Extensions     : ipi,pmu,sse,hsm,rfnc,fwft,time,base,legacy,dbcn,dbtr
Experimental SBI Extensions : none

Domain0 Name                : root
Domain0 Init Order          : 0xffffffff
Domain0 Boot HART           : 0
Domain0 HARTs               : 0x0*,0x1*,0x2*,0x3*
Domain0 Region00            : 0x0000008004240000-0x000000800425ffff M: (F,R,W) S/U: ()
Domain0 Region01            : 0x0000008004200000-0x000000800423ffff M: (F,R,X) S/U: ()
Domain0 Region02            : 0x0000000012007000-0x0000000012007fff M: (I,R,W) S/U: (R,W)
Domain0 Region03            : 0x0000000002000000-0x000000000200ffff M: (I,R,W) S/U: ()
Domain0 Region04            : 0x0000000010000000-0x0000000011ffffff M: (I,R,W) S/U: (R,W)
Domain0 Region05            : 0x0000000000000000-0xffffffffffffffff M: () S/U: (R,W,X)
Domain0 Next Address        : 0x0000008600200000
Domain0 Next Arg1           : 0x0000008006400000
Domain0 Next Mode           : S-mode
Domain0 SysReset            : yes
Domain0 SysSuspend          : yes

Boot HART ID                : 0
Boot HART Domain            : root
Boot HART Priv Version      : v1.11
Boot HART Base ISA          : rv64imafdc
Boot HART ISA Extensions    : zihpm,sdtrig,f,d
Boot HART PMP Count         : 8
Boot HART PMP Granularity   : 2 bits
Boot HART PMP Address Bits  : 38
Boot HART MHPM Info         : 29 (0xfffffff8)
Boot HART Debug Triggers    : 1 triggers
Boot HART MIDELEG           : 0x0000000000000222
Boot HART MEDELEG           : 0x000000000000b109
[    0.000000] Linux version 6.12.112-etsoc1-maxion (shelley@esperanto-flash) (riscv64-linux-gnu-gcc (Ubuntu 11.4.0-1ubuntu1~22.04) 11.4.0, GNU ld (GNU Binutils for Ubuntu) 2.38) #1 SMP Tue Oct  6 09:48:28 PDT 2026
[    0.000000] Machine model: Esperanto ET-SoC-1 (Maxion)
[    0.000000] SBI specification v3.0 detected
[    0.000000] SBI implementation ID=0x1 Version=0x10009
[    0.000000] SBI TIME extension detected
[    0.000000] SBI IPI extension detected
[    0.000000] SBI RFENCE extension detected
[    0.000000] SBI DBCN extension detected
[    0.000000] earlycon: sbi0 at I/O port 0x0 (options '')
[    0.000000] printk: legacy bootconsole [sbi0] enabled
[    0.000000] Disabled 4-level and 5-level paging
[    0.000000] efi: UEFI not found.
[    0.000000] OF: reserved mem: 0x0000008004200000..0x000000800423ffff (256 KiB) nomap non-reusable mmode_resv1@80,4200000
[    0.000000] OF: reserved mem: 0x0000008004240000..0x000000800425ffff (128 KiB) nomap non-reusable mmode_resv0@80,4240000
[    0.000000] Zone ranges:
[    0.000000]   DMA32    empty
[    0.000000]   Normal   [mem 0x0000008600000000-0x000000863fffffff]
[    0.000000] Movable zone start for each node
[    0.000000] Early memory node ranges
[    0.000000]   node   0: [mem 0x0000008600000000-0x000000863fffffff]
[    0.000000] Initmem setup node 0 [mem 0x0000008600000000-0x000000863fffffff]
[    0.000000] SBI HSM extension detected
[    0.000000] riscv: base ISA extensions acdfim
[    0.000000] riscv: ELF capabilities acdfim
[    0.000000] percpu: Embedded 20 pages/cpu s49576 r0 d32344 u81920
[    0.000000] Kernel command line: earlycon=sbi console=ttyS0,115200n8 no4lvl
[    0.000000] Dentry cache hash table entries: 131072 (order: 8, 1048576 bytes, linear)
[    0.000000] Inode-cache hash table entries: 65536 (order: 7, 524288 bytes, linear)
[    0.000000] Built 1 zonelists, mobility grouping on.  Total pages: 262144
[    0.000000] mem auto-init: stack:off, heap alloc:off, heap free:off
[    0.000000] software IO TLB: area num 4.
[    0.000000] software IO TLB: swiotlb_memblock_alloc: Failed to allocate 67108864 bytes tlb structure
[    0.000000] software IO TLB: swiotlb_memblock_alloc: Failed to allocate 33554432 bytes tlb structure
[    0.000000] software IO TLB: swiotlb_memblock_alloc: Failed to allocate 16777216 bytes tlb structure
[    0.000000] software IO TLB: swiotlb_memblock_alloc: Failed to allocate 8388608 bytes tlb structure
[    0.000000] software IO TLB: swiotlb_memblock_alloc: Failed to allocate 4194304 bytes tlb structure
[    0.000000] software IO TLB: swiotlb_memblock_alloc: Failed to allocate 2097152 bytes tlb structure
[    0.000000] software IO TLB: swiotlb_memblock_alloc: Failed to allocate 1048576 bytes tlb structure
[    0.000000] Virtual kernel memory layout:
[    0.000000]       fixmap : 0xffffffc4fea00000 - 0xffffffc4ff000000   (6144 kB)
[    0.000000]       pci io : 0xffffffc4ff000000 - 0xffffffc500000000   (  16 MB)
[    0.000000]      vmemmap : 0xffffffc500000000 - 0xffffffc600000000   (4096 MB)
[    0.000000]      vmalloc : 0xffffffc600000000 - 0xffffffd600000000   (  64 GB)
[    0.000000]      modules : 0xffffffff0114c000 - 0xffffffff80000000   (2030 MB)
[    0.000000]       lowmem : 0xffffffd600000000 - 0xffffffd640000000   (1024 MB)
[    0.000000]       kernel : 0xffffffff80000000 - 0xffffffffffffffff   (2047 MB)
[    0.000000] SLUB: HWalign=64, Order=0-3, MinObjects=0, CPUs=4, Nodes=1
[    0.000000] rcu: Hierarchical RCU implementation.
[    0.000000] rcu: 	RCU debug extended QS entry/exit.
[    0.000000] 	Tracing variant of Tasks RCU enabled.
[    0.000000] rcu: RCU calculated value of scheduler-enlistment delay is 25 jiffies.
[    0.000000] RCU Tasks Trace: Setting shift to 2 and lim to 1 rcu_task_cb_adjust=1 rcu_task_cpu_ids=4.
[    0.000000] NR_IRQS: 64, nr_irqs: 64, preallocated irqs: 0
[    0.000000] riscv-intc: 64 local interrupts mapped
[    0.000000] riscv: providing IPIs using SBI IPI extension
[    0.000000] rcu: srcu_init: Setting srcu_struct sizes based on contention.
[    0.000000] clocksource: jiffies: mask: 0xffffffff max_cycles: 0xffffffff, max_idle_ns: 7645041785100000 ns
[    0.000000] clocksource: riscv_clocksource: mask: 0xffffffffffffffff max_cycles: 0x1b8d7bcbb, max_idle_ns: 881590404932 ns
[    0.000009] sched_clock: 64 bits at 3733kHz, resolution 267ns, wraps every 4398046511024ns
[    0.021381] Calibrating delay loop (skipped), value calculated using timer frequency.. 7.46 BogoMIPS (lpj=14933)
[    0.046705] pid_max: default: 32768 minimum: 301
[    0.058322] LSM: initializing lsm=capability
[    0.069597] Mount-cache hash table entries: 2048 (order: 2, 16384 bytes, linear)
[    0.087846] Mountpoint-cache hash table entries: 2048 (order: 2, 16384 bytes, linear)
[    0.120560] riscv: ELF compat mode unsupported
[    0.120621] ASID allocator disabled (0 bits)
[    0.142846] rcu: Hierarchical SRCU implementation.
[    0.154526] rcu: 	Max phase no-delay instances is 1000.
[    0.169196] Timer migration: 1 hierarchy levels; 8 children per group; 1 crossnode level
[    0.190135] EFI services will not be available.
[    0.202967] smp: Bringing up secondary CPUs ...
[    0.225617] smp: Brought up 1 node, 4 CPUs
[    0.239457] Memory: 990236K/1048576K available (7269K kernel code, 4779K rwdata, 2048K rodata, 2235K init, 452K bss, 54676K reserved, 0K cma-reserved)
[    0.275987] devtmpfs: initialized
[    0.290631] futex hash table entries: 1024 (order: 4, 65536 bytes, linear)
[    0.308715] pinctrl core: initialized pinctrl subsystem
[    0.322530] DMI not present or invalid.
[    0.333853] NET: Registered PF_NETLINK/PF_ROUTE protocol family
[    0.349644] DMA: preallocated 128 KiB GFP_KERNEL pool for atomic allocations
[    0.366998] DMA: failed to allocate 128 KiB GFP_KERNEL|GFP_DMA32 pool for atomic allocation
[    0.387960] audit: initializing netlink subsys (disabled)
[    0.402131] audit: type=2000 audit(0.112:1): state=initialized audit_enabled=0 res=1
[    0.402832] thermal_sys: Registered thermal governor 'step_wise'
[    0.421477] cpuidle: using governor menu
[    0.482207] cpu1: Ratio of byte access time to unaligned word access is 0.00, unaligned accesses are slow
[    0.482209] cpu3: Ratio of byte access time to unaligned word access is 0.00, unaligned accesses are slow
[    0.482209] cpu2: Ratio of byte access time to unaligned word access is 0.00, unaligned accesses are slow
[    0.586976] cpu0: Ratio of byte access time to unaligned word access is 0.00, unaligned accesses are slow
[    0.618985] HugeTLB: registered 2.00 MiB page size, pre-allocated 0 pages
[    0.635664] HugeTLB: 28 KiB vmemmap can be freed for a 2.00 MiB page
[    0.653690] ACPI: Interpreter disabled.
[    0.665979] SCSI subsystem initialized
[    0.676287] mc: Linux media interface: v0.10
[    0.686843] videodev: Linux video capture interface: v2.00
[    0.705077] clocksource: Switched to clocksource riscv_clocksource
[    0.722682] pnp: PnP ACPI: disabled
[    0.738794] NET: Registered PF_INET protocol family
[    0.751736] IP idents hash table entries: 16384 (order: 5, 131072 bytes, linear)
[    0.775806] tcp_listen_portaddr_hash hash table entries: 512 (order: 2, 16384 bytes, linear)
[    0.796749] Table-perturb hash table entries: 65536 (order: 6, 262144 bytes, linear)
[    0.815994] TCP established hash table entries: 8192 (order: 4, 65536 bytes, linear)
[    0.835651] TCP bind hash table entries: 8192 (order: 7, 524288 bytes, linear)
[    0.855937] TCP: Hash tables configured (established 8192 bind 8192)
[    0.872195] UDP hash table entries: 512 (order: 4, 49152 bytes, linear)
[    0.888724] UDP-Lite hash table entries: 512 (order: 4, 49152 bytes, linear)
[    0.906861] NET: Registered PF_UNIX/PF_LOCAL protocol family
[    0.921175] kvm [1]: hypervisor extension not available
[    0.923583] Unpacking initramfs...
[    0.938283] workingset: timestamp_bits=46 max_order=18 bucket_order=0
[    0.965270] Freeing initrd memory: 1580K
[    1.236964] NET: Registered PF_ALG protocol family
[    1.249146] Block layer SCSI generic (bsg) driver version 0.4 loaded (major 246)
[    1.268384] io scheduler mq-deadline registered
[    1.279500] io scheduler kyber registered
[    1.289534] io scheduler bfq registered
[    1.302649] riscv-plic: interrupt-controller@10000000: mapped 41 interrupts with 4 handlers for 8 contexts.
[    1.329156] SBI CPPC extension NOT detected!!
[    1.640623] Serial: 8250/16550 driver, 4 ports, IRQ sharing disabled
[    1.665443] printk: legacy console [ttyS0] disabled
[    1.679026] 12007000.serial: ttyS0 at MMIO 0x12007000 (irq = 12, base_baud = 1562500) is a 16550A
[    1.701299] printk: legacy console [ttyS0] enabled
[    1.701299] printk: legacy console [ttyS0] enabled
[    1.725183] printk: legacy bootconsole [sbi0] disabled
[    1.725183] printk: legacy bootconsole [sbi0] disabled
[    1.782172] loop: module loaded
[    1.793966] device-mapper: ioctl: 4.48.0-ioctl (2023-03-01) initialised: dm-devel@lists.linux.dev
[    1.818231] riscv-pmu-sbi: SBI PMU extension is available
[    1.832109] riscv-pmu-sbi: 16 firmware and 31 hardware counters
[    1.847043] riscv-pmu-sbi: Perf sampling/filtering is not supported as sscof extension is not available
[    1.872894] Initializing XFRM netlink socket
[    1.883908] NET: Registered PF_PACKET protocol family
[    1.896834] can: controller area network core
[    1.908148] NET: Registered PF_CAN protocol family
[    1.920296] can: raw protocol
[    1.927975] can: broadcast manager protocol
[    1.938658] can: netlink gateway - max_hops=1
[    1.949820] 8021q: 802.1Q VLAN Support v1.8
[    1.960728] Key type dns_resolver registered
[    2.040065] debug_vm_pgtable: [debug_vm_pgtable         ]: Validating architecture page table helpers
[    2.066537] clk: Disabling unused clocks
[    2.078473] dw-apb-uart 12007000.serial: forbid DMA for kernel console
[    2.103196] Freeing unused kernel image (initmem) memory: 2232K
[    2.118415] Run /init as init process

=== Linux on the ET-SoC-1 Maxion cores ===
Linux maxion 6.12.112-etsoc1-maxion #1 SMP Tue Oct  6 09:48:28 PDT 2026 riscv64 GNU/Linux
--- cpus:
processor	: 0
hart		: 0
mmu		: sv39
hart isa	: rv64imafdc_zicntr_zicsr_zifencei_zca_zcd
processor	: 1
hart		: 1
mmu		: sv39
hart isa	: rv64imafdc_zicntr_zicsr_zifencei_zca_zcd
processor	: 2
hart		: 2
mmu		: sv39
hart isa	: rv64imafdc_zicntr_zicsr_zifencei_zca_zcd
processor	: 3
hart		: 3
mmu		: sv39
hart isa	: rv64imafdc_zicntr_zicsr_zifencei_zca_zcd
--- memory:
              total        used        free      shared  buff/cache   available
Mem:            974          20         952           2           2         946
Swap:             0           0           0
--- interrupts:
           CPU0       CPU1       CPU2       CPU3
 10:        169        115        245        308  RISC-V INTC   5 Edge      riscv-timer
 12:          4          0          0          0  SiFive PLIC  15 Edge      ttyS0
IPI0:         6         23          5         12  Rescheduling interrupts
IPI1:       138         30        584        587  Function call interrupts
IPI2:         0          0          0          0  CPU stop interrupts
IPI3:         0          0          0          0  CPU stop (for crash dump) interrupts
IPI4:         0          0          0          0  IRQ work interrupts
IPI5:         0          0          0          0  Timer broadcast interrupts
IPI6:         0          0          0          0  CPU backtrace interrupts
IPI7:         0          0          0          0  KGDB roundup interrupts
--- cmdline: earlycon=sbi console=ttyS0,115200n8 no4lvl
--- CPU-affinity smoke test (not a stress test)
loop PASS, Cpus_allowed_list:	0
loop PASS, Cpus_allowed_list:	1
loop PASS, Cpus_allowed_list:	2
loop PASS, Cpus_allowed_list:	3
--- uptime: 4.94 s
Shell on /dev/console. Do not open hvc0 and ttyS0 together: they share UART1.


BusyBox v1.37.0 (Debian 1:1.37.0-6+b9) built-in shell (ash)
Enter 'help' for a list of built-in commands.

~ #
```

## Appendix B — complete recorded one-CPU UART boot

Source: `/var/lib/shelley/work/logs/mxlinux-single/usb3.log`.
Only CR, terminal escape sequences and trailing spaces removed; no kernel lines omitted.

```text
[MAXION] boot stub, hart 0000000000000000 misa=800000000014112d mvendorid=00000000000005e5 marchid=8000000000000002 mimpid=0000000000000001 mtime=0000000425505200
[MAXION] probe [0000008004200000] = 4942534f0800006f
[MAXION] jumping to 0000008004200000

OpenSBI v1.9
   ____                    _____ ____ _____
  / __ \                  / ____|  _ \_   _|
 | |  | |_ __   ___ _ __ | (___ | |_) || |
 | |  | | '_ \ / _ \ '_ \ \___ \|  _ < | |
 | |__| | |_) |  __/ | | |____) | |_) || |_
  \____/| .__/ \___|_| |_|_____/|____/_____|
        | |
        |_|

Platform Name               : Esperanto ET-SoC-1 (Maxion)
Platform Features           : medeleg
Platform HART Count         : 4
Platform HART Protection    : pmp
Platform IPI Device         : aclint-mswi
Platform Timer Device       : aclint-mtimer @ 3733333Hz
Platform Console Device     : uart8250
Platform HSM Device         : ---
Platform PMU Device         : ---
Platform Reboot Device      : ---
Platform Shutdown Device    : ---
Platform Suspend Device     : ---
Platform CPPC Device        : ---
Firmware Base               : 0x8004200000
Firmware Size               : 365 KB
Firmware RW Offset          : 0x40000
Firmware RW Size            : 109 KB
Firmware Heap Offset        : 0x4f000
Firmware Heap Size          : 49 KB (total), 0 KB (reserved), 13 KB (used), 34 KB (free)
Firmware Scratch Size       : 4096 B (total), 504 B (used), 3592 B (free)
Runtime SBI Version         : 3.0
Standard SBI Extensions     : ipi,pmu,sse,hsm,rfnc,fwft,time,base,legacy,dbcn,dbtr
Experimental SBI Extensions : none

Domain0 Name                : root
Domain0 Init Order          : 0xffffffff
Domain0 Boot HART           : 0
Domain0 HARTs               : 0x0*,0x1*,0x2*,0x3*
Domain0 Region00            : 0x0000008004240000-0x000000800425ffff M: (F,R,W) S/U: ()
Domain0 Region01            : 0x0000008004200000-0x000000800423ffff M: (F,R,X) S/U: ()
Domain0 Region02            : 0x0000000012007000-0x0000000012007fff M: (I,R,W) S/U: (R,W)
Domain0 Region03            : 0x0000000002000000-0x000000000200ffff M: (I,R,W) S/U: ()
Domain0 Region04            : 0x0000000010000000-0x0000000011ffffff M: (I,R,W) S/U: (R,W)
Domain0 Region05            : 0x0000000000000000-0xffffffffffffffff M: () S/U: (R,W,X)
Domain0 Next Address        : 0x0000008600200000
Domain0 Next Arg1           : 0x0000008006400000
Domain0 Next Mode           : S-mode
Domain0 SysReset            : yes
Domain0 SysSuspend          : yes

Boot HART ID                : 0
Boot HART Domain            : root
Boot HART Priv Version      : v1.11
Boot HART Base ISA          : rv64imafdc
Boot HART ISA Extensions    : zihpm,sdtrig,f,d
Boot HART PMP Count         : 8
Boot HART PMP Granularity   : 2 bits
Boot HART PMP Address Bits  : 38
Boot HART MHPM Info         : 29 (0xfffffff8)
Boot HART Debug Triggers    : 1 triggers
Boot HART MIDELEG           : 0x0000000000000222
Boot HART MEDELEG           : 0x000000000000b109
[    0.000000] Linux version 6.12.112-etsoc1-maxion (shelley@esperanto-flash) (riscv64-linux-gnu-gcc (Ubuntu 11.4.0-1ubuntu1~22.04) 11.4.0, GNU ld (GNU Binutils for Ubuntu) 2.38) #3 SMP Tue Oct  6 08:54:08 PDT 2026
[    0.000000] Machine model: Esperanto ET-SoC-1 (Maxion)
[    0.000000] SBI specification v3.0 detected
[    0.000000] SBI implementation ID=0x1 Version=0x10009
[    0.000000] SBI TIME extension detected
[    0.000000] SBI IPI extension detected
[    0.000000] SBI RFENCE extension detected
[    0.000000] SBI DBCN extension detected
[    0.000000] earlycon: sbi0 at I/O port 0x0 (options '')
[    0.000000] printk: legacy bootconsole [sbi0] enabled
[    0.000000] Disabled 4-level and 5-level paging
[    0.000000] efi: UEFI not found.
[    0.000000] OF: reserved mem: 0x0000008004200000..0x000000800423ffff (256 KiB) nomap non-reusable mmode_resv1@80,4200000
[    0.000000] OF: reserved mem: 0x0000008004240000..0x000000800425ffff (128 KiB) nomap non-reusable mmode_resv0@80,4240000
[    0.000000] Zone ranges:
[    0.000000]   DMA32    empty
[    0.000000]   Normal   [mem 0x0000008600000000-0x000000863fffffff]
[    0.000000] Movable zone start for each node
[    0.000000] Early memory node ranges
[    0.000000]   node   0: [mem 0x0000008600000000-0x000000863fffffff]
[    0.000000] Initmem setup node 0 [mem 0x0000008600000000-0x000000863fffffff]
[    0.000000] SBI HSM extension detected
[    0.000000] riscv: base ISA extensions acdfim
[    0.000000] riscv: ELF capabilities acdfim
[    0.000000] percpu: Embedded 20 pages/cpu s49576 r0 d32344 u81920
[    0.000000] Kernel command line: earlycon=sbi console=ttyS0,115200n8 no4lvl maxcpus=1
[    0.000000] Dentry cache hash table entries: 131072 (order: 8, 1048576 bytes, linear)
[    0.000000] Inode-cache hash table entries: 65536 (order: 7, 524288 bytes, linear)
[    0.000000] Built 1 zonelists, mobility grouping on.  Total pages: 262144
[    0.000000] mem auto-init: stack:off, heap alloc:off, heap free:off
[    0.000000] software IO TLB: area num 4.
[    0.000000] software IO TLB: swiotlb_memblock_alloc: Failed to allocate 67108864 bytes tlb structure
[    0.000000] software IO TLB: swiotlb_memblock_alloc: Failed to allocate 33554432 bytes tlb structure
[    0.000000] software IO TLB: swiotlb_memblock_alloc: Failed to allocate 16777216 bytes tlb structure
[    0.000000] software IO TLB: swiotlb_memblock_alloc: Failed to allocate 8388608 bytes tlb structure
[    0.000000] software IO TLB: swiotlb_memblock_alloc: Failed to allocate 4194304 bytes tlb structure
[    0.000000] software IO TLB: swiotlb_memblock_alloc: Failed to allocate 2097152 bytes tlb structure
[    0.000000] software IO TLB: swiotlb_memblock_alloc: Failed to allocate 1048576 bytes tlb structure
[    0.000000] Virtual kernel memory layout:
[    0.000000]       fixmap : 0xffffffc4fea00000 - 0xffffffc4ff000000   (6144 kB)
[    0.000000]       pci io : 0xffffffc4ff000000 - 0xffffffc500000000   (  16 MB)
[    0.000000]      vmemmap : 0xffffffc500000000 - 0xffffffc600000000   (4096 MB)
[    0.000000]      vmalloc : 0xffffffc600000000 - 0xffffffd600000000   (  64 GB)
[    0.000000]      modules : 0xffffffff0114c000 - 0xffffffff80000000   (2030 MB)
[    0.000000]       lowmem : 0xffffffd600000000 - 0xffffffd640000000   (1024 MB)
[    0.000000]       kernel : 0xffffffff80000000 - 0xffffffffffffffff   (2047 MB)
[    0.000000] SLUB: HWalign=64, Order=0-3, MinObjects=0, CPUs=4, Nodes=1
[    0.000000] rcu: Hierarchical RCU implementation.
[    0.000000] rcu: 	RCU debug extended QS entry/exit.
[    0.000000] 	Tracing variant of Tasks RCU enabled.
[    0.000000] rcu: RCU calculated value of scheduler-enlistment delay is 25 jiffies.
[    0.000000] RCU Tasks Trace: Setting shift to 2 and lim to 1 rcu_task_cb_adjust=1 rcu_task_cpu_ids=4.
[    0.000000] NR_IRQS: 64, nr_irqs: 64, preallocated irqs: 0
[    0.000000] riscv-intc: 64 local interrupts mapped
[    0.000000] riscv: providing IPIs using SBI IPI extension
[    0.000000] rcu: srcu_init: Setting srcu_struct sizes based on contention.
[    0.000000] clocksource: jiffies: mask: 0xffffffff max_cycles: 0xffffffff, max_idle_ns: 7645041785100000 ns
[    0.000000] clocksource: riscv_clocksource: mask: 0xffffffffffffffff max_cycles: 0x1b8d7bcbb, max_idle_ns: 881590404932 ns
[    0.000007] sched_clock: 64 bits at 3733kHz, resolution 267ns, wraps every 4398046511024ns
[    0.021385] Calibrating delay loop (skipped), value calculated using timer frequency.. 7.46 BogoMIPS (lpj=14933)
[    0.046701] pid_max: default: 32768 minimum: 301
[    0.058332] LSM: initializing lsm=capability
[    0.069586] Mount-cache hash table entries: 2048 (order: 2, 16384 bytes, linear)
[    0.087837] Mountpoint-cache hash table entries: 2048 (order: 2, 16384 bytes, linear)
[    0.120665] riscv: ELF compat mode unsupported
[    0.120724] ASID allocator disabled (0 bits)
[    0.142963] rcu: Hierarchical SRCU implementation.
[    0.154638] rcu: 	Max phase no-delay instances is 1000.
[    0.169333] Timer migration: 1 hierarchy levels; 8 children per group; 1 crossnode level
[    0.190249] EFI services will not be available.
[    0.203084] smp: Bringing up secondary CPUs ...
[    0.214179] smp: Brought up 1 node, 1 CPU
[    0.224791] Memory: 990236K/1048576K available (7269K kernel code, 4779K rwdata, 2048K rodata, 2235K init, 452K bss, 54676K reserved, 0K cma-reserved)
[    0.260902] devtmpfs: initialized
[    0.275359] futex hash table entries: 1024 (order: 4, 65536 bytes, linear)
[    0.293417] pinctrl core: initialized pinctrl subsystem
[    0.307191] DMI not present or invalid.
[    0.318495] NET: Registered PF_NETLINK/PF_ROUTE protocol family
[    0.334380] DMA: preallocated 128 KiB GFP_KERNEL pool for atomic allocations
[    0.351763] DMA: failed to allocate 128 KiB GFP_KERNEL|GFP_DMA32 pool for atomic allocation
[    0.372694] audit: initializing netlink subsys (disabled)
[    0.387486] thermal_sys: Registered thermal governor 'step_wise'
[    0.387787] audit: type=2000 audit(0.104:1): state=initialized audit_enabled=0 res=1
[    0.421841] cpuidle: using governor menu
[    0.463868] cpu0: Ratio of byte access time to unaligned word access is 0.00, unaligned accesses are slow
[    0.494936] HugeTLB: registered 2.00 MiB page size, pre-allocated 0 pages
[    0.511606] HugeTLB: 28 KiB vmemmap can be freed for a 2.00 MiB page
[    0.529819] ACPI: Interpreter disabled.
[    0.541359] SCSI subsystem initialized
[    0.551413] mc: Linux media interface: v0.10
[    0.561996] videodev: Linux video capture interface: v2.00
[    0.580234] clocksource: Switched to clocksource riscv_clocksource
[    0.597674] pnp: PnP ACPI: disabled
[    0.613043] NET: Registered PF_INET protocol family
[    0.625938] IP idents hash table entries: 16384 (order: 5, 131072 bytes, linear)
[    0.649847] tcp_listen_portaddr_hash hash table entries: 512 (order: 2, 16384 bytes, linear)
[    0.670766] Table-perturb hash table entries: 65536 (order: 6, 262144 bytes, linear)
[    0.690013] TCP established hash table entries: 8192 (order: 4, 65536 bytes, linear)
[    0.709647] TCP bind hash table entries: 8192 (order: 7, 524288 bytes, linear)
[    0.730043] TCP: Hash tables configured (established 8192 bind 8192)
[    0.746264] UDP hash table entries: 512 (order: 4, 49152 bytes, linear)
[    0.762785] UDP-Lite hash table entries: 512 (order: 4, 49152 bytes, linear)
[    0.780981] NET: Registered PF_UNIX/PF_LOCAL protocol family
[    0.795175] kvm [1]: hypervisor extension not available
[    0.813922] Unpacking initramfs...
[    0.844694] Freeing initrd memory: 1580K
[    0.854776] workingset: timestamp_bits=46 max_order=18 bucket_order=0
[    1.146107] NET: Registered PF_ALG protocol family
[    1.158099] Block layer SCSI generic (bsg) driver version 0.4 loaded (major 246)
[    1.177251] io scheduler mq-deadline registered
[    1.188329] io scheduler kyber registered
[    1.198400] io scheduler bfq registered
[    1.210258] riscv-plic: interrupt-controller@10000000: mapped 41 interrupts with 4 handlers for 8 contexts.
[    1.236874] SBI CPPC extension NOT detected!!
[    1.524925] Serial: 8250/16550 driver, 4 ports, IRQ sharing disabled
[    1.549379] printk: legacy console [ttyS0] disabled
[    1.562947] 12007000.serial: ttyS0 at MMIO 0x12007000 (irq = 12, base_baud = 1562500) is a 16550A
[    1.585036] printk: legacy console [ttyS0] enabled
[    1.585036] printk: legacy console [ttyS0] enabled
[    1.608819] printk: legacy bootconsole [sbi0] disabled
[    1.608819] printk: legacy bootconsole [sbi0] disabled
[    1.664461] loop: module loaded
[    1.676035] device-mapper: ioctl: 4.48.0-ioctl (2023-03-01) initialised: dm-devel@lists.linux.dev
[    1.700363] riscv-pmu-sbi: SBI PMU extension is available
[    1.714212] riscv-pmu-sbi: 16 firmware and 31 hardware counters
[    1.729150] riscv-pmu-sbi: Perf sampling/filtering is not supported as sscof extension is not available
[    1.754533] Initializing XFRM netlink socket
[    1.765516] NET: Registered PF_PACKET protocol family
[    1.778412] can: controller area network core
[    1.789772] NET: Registered PF_CAN protocol family
[    1.801905] can: raw protocol
[    1.809536] can: broadcast manager protocol
[    1.820253] can: netlink gateway - max_hops=1
[    1.831328] 8021q: 802.1Q VLAN Support v1.8
[    1.842174] Key type dns_resolver registered
[    1.917791] debug_vm_pgtable: [debug_vm_pgtable         ]: Validating architecture page table helpers
[    1.943089] clk: Disabling unused clocks
[    1.957247] dw-apb-uart 12007000.serial: forbid DMA for kernel console
[    1.981856] Freeing unused kernel image (initmem) memory: 2232K
[    1.996993] Run /init as init process

=== Linux on the ET-SoC-1 Maxion cores ===
Linux maxion 6.12.112-etsoc1-maxion #3 SMP Tue Oct  6 08:54:08 PDT 2026 riscv64 GNU/Linux
--- cpus:
processor	: 0
hart		: 0
mmu		: sv39
hart isa	: rv64imafdc_zicntr_zicsr_zifencei_zca_zcd
--- memory:
              total        used        free      shared  buff/cache   available
Mem:            974          13         959           2           2         954
Swap:             0           0           0
--- interrupts:
           CPU0
 10:        315  RISC-V INTC   5 Edge      riscv-timer
 12:          6  SiFive PLIC  15 Edge      ttyS0
IPI0:         0  Rescheduling interrupts
IPI1:         0  Function call interrupts
IPI2:         0  CPU stop interrupts
IPI3:         0  CPU stop (for crash dump) interrupts
IPI4:         0  IRQ work interrupts
IPI5:         0  Timer broadcast interrupts
IPI6:         0  CPU backtrace interrupts
IPI7:         0  KGDB roundup interrupts
--- cmdline: earlycon=sbi console=ttyS0,115200n8 no4lvl maxcpus=1
--- CPU-affinity smoke test (not a stress test)
loop PASS, Cpus_allowed_list:	0
--- uptime: 2.56 s
Shell on /dev/console. Do not open hvc0 and ttyS0 together: they share UART1.


BusyBox v1.37.0 (Debian 1:1.37.0-6+b9) built-in shell (ash)
Enter 'help' for a list of built-in commands.

~ #
```
