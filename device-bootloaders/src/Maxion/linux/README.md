# Linux on the ET-SoC-1 Maxions — Phase D

Verified on esperanto-soc5, October 6, 2026: Linux 6.12.112 boots to a static
BusyBox shell, both with `maxcpus=1` and with all four CPUs. Sv39, SBI timers/IPIs,
UART1 interrupts, per-CPU process affinity, and CPU3 offline/online work.
This is a development bring-up, not a production port.

**Clock correction validated October 10, 2026:** the common DT now uses
**9,330,000 Hz**, a nominal integer rate consistent with independent host-clock
bounds. A fresh boot using that value passed repeated host-timed 10/30-second
sleeps. The historical 3,733,333 Hz value, derived from incorrectly scaled SP
scheduler ticks, made Linux time approximately 2.5x fast; archived timings with
that value remain miscalibrated. This changes software time interpretation, not
PLLs or SP RTOS settings. The saved firmware's **1 GHz** core target (despite the
legacy `MAXION_PLL_MHZ_1500` name) is still a programmed target, **not a measured
CPU frequency**. See [`ClockValidation.md`](../../../doc/Maxion/ClockValidation.md)
for measurements, uncertainty and scope; this is not exact calibration for every
chip or qualification of benchmark scores.

For copy-paste commands and captured output at every stage, including complete
one/four-CPU UART transcripts, see
[`LinuxBootWalkthrough.md`](../../../doc/Maxion/LinuxBootWalkthrough.md).

## Exclusive memory ownership is mandatory

The 1 GiB window `[0x8600000000, 0x8640000000)` is **inside** the host-managed
allocator's range. Its high address does not reserve it. Stop SDK workloads and
allocators before starting Linux, and do not perform OTA while it runs (OpenSBI
also occupies the firmware-update scratch area). A real coexistence solution
needs an explicit carveout from the MM/host-advertised memory range. The pinned
OpenSBI generic build also relocates the DTB to host-managed `0x8006400000`;
reserving just the high Linux window would not cover all of this recipe's writes.

`et-mxlinux --exclusive` acknowledges this requirement; it does not implement a
lock or reservation. Check the other user's/conversation's idle guard before any
card operation, and retain exclusive access after the capture finishes.

## Build

Dependencies: `gcc-riscv64-linux-gnu`, `binutils-riscv64-linux-gnu`, `make`, `gcc`,
`bison`, `flex`, `libssl-dev`, `libelf-dev`, `bc`, `python3`, `dtc`, `patch`, `git`.
Host tooling additionally uses `pyserial` and SSH access to the card's host.
These scripts apply the included required patches to the supplied source trees;
use dedicated working copies.

Validated inputs (pin these, rather than assuming arbitrary future versions):

| Input | Version / SHA-256 |
|---|---|
| OpenSBI | commit `6ad246a1494807ee91e36ffcf60e4c30bb309d45` (v1.9 development tree) |
| kernel.org `linux-6.12.112.tar.xz` | `164dc9d1f6c93c61a15e1f071c48379b467f2b17c469cce7223471968208ed03` |
| Debian `busybox-static_1.37.0-6+b9_riscv64.deb` | `4add476d2b185c5b487c285b38d790f0881a7e4a8e2ddde835f917e770eb8633` |
| Extracted `usr/bin/busybox` | `659d3048d0849dcd03308ece5214c896f657dde1c76ab7a30e9727e3ed8d309b` |

From `device-bootloaders/src/Maxion/`:

```sh
linux/build-linux.sh /tmp/mx/linux /tmp/mx/linux-build
opensbi/build-opensbi.sh /tmp/opensbi /tmp/mx/out
linux/build-initramfs.sh /tmp/mx/dl/bb/usr/bin/busybox \
    /tmp/mx/out/initramfs.cpio /tmp/mx/linux-build
```

The kernel fragment is merged over RISC-V defconfig and verified after Kconfig
resolution. The initramfs uses `usr/gen_init_cpio` to create root-owned files and
device nodes without root privileges. `init` mounts proc/sys/devtmpfs, runs a
CPU-affinity smoke test, and opens an unauthenticated local root shell.
The OpenSBI progress-marker patch is optional; a fresh build with **only** the
required patches was also boot-tested.

## Load and run (no reflash)

Use the Phase C linux-variant BL2 with `DM_CMD_MAXION_CTL`. The resident
`flash-maxion-opensbi3.bin` also restores UART1 to 115200 on every Maxion START.
On the machine with the card's USB consoles, with sibling `et-dev` installed:

```sh
et-dev/bin/et-mxlinux --exclusive --logdir /var/lib/shelley/work/logs/mxlinux
et-dev/bin/et-mxsh -t 3 'uname -a' 'cat /proc/interrupts'
et-dev/bin/et-mxsh -i                  # Ctrl-] to exit the terminal, NOT to stop Linux

# Single-core boot of the same SMP kernel (OpenSBI still owns the other harts):
et-dev/bin/et-mxlinux --exclusive \
    --bootargs 'earlycon=sbi console=ttyS0,115200n8 no4lvl maxcpus=1'

# Finish testing: replace Linux with a freshly staged hello payload:
scp /tmp/mx/out/fw_payload.bin root@esperanto-soc5:/root/mx/fw_payload.bin
et-dev/bin/et-mxrun /var/lib/shelley/work/logs/mx-restore 10 \
    boot /root/mx/fw_payload.bin --harts 0xf
```

The launcher makes the DTB using cpp + dtc (including the exact initrd end),
copies four files to soc5, starts console capture, checks the idle guard, then
uses `et-maxion boot` to STOP/evict, stage/read-back verify, and START.
The boot stub passes the source DTB in `a1`; `fw_jump` uses it, relocates it, and
passes the relocated tree to Linux. The pinned generic platform defaults to
`FW_JUMP_FDT_OFFSET=0x2200000`, giving `0x8006400000` relative to the firmware base.
The captured `Domain0 Next Arg1` confirms that address.
Inspect the captured boot log: success from the DM command means START completed,
not that the kernel reached userspace.

| Object | Device address |
|---|---|
| OpenSBI `fw_jump.bin` / entry | `0x8004200000` (SP scratch, outside Linux RAM) |
| Linux RAM, 1 GiB | `0x8600000000` |
| Raw, uncompressed Linux `Image` / entry | `0x8600200000` (2 MiB aligned) |
| Host-staged source DTB | `0x860f000000` |
| OpenSBI-relocated DTB handed to Linux | `0x8006400000` |
| Uncompressed `initramfs.cpio` | `0x8610000000` |

OpenSBI adds its actual PMP-protected firmware reservations to the DT. Linux's
memory node contains only the high window, not the intervening address space.
Do not relocate just the Image: `FW_JUMP_ADDR` and the launcher layout must agree.

## Attach to an already-running BusyBox shell

The USB UART is on **esperanto-flash**, not the PCIe host esperanto-soc5. After the
boot capture has finished and released the ports, log into esperanto-flash and run:

```sh
picocom -b 115200 -f n -y n -d 8 -p 1 /dev/ttyUSB3
```

Press Enter to get the existing `~ #` prompt. This is 115200 baud, 8N1, with no
flow control. Detach with **Ctrl-A, then Ctrl-X**; Linux keeps running. Do not use
`exit` or Ctrl-D to detach from the PID-1 shell. The alternative relay is
`/var/lib/shelley/work/et-dev/bin/et-mxsh -i` (detach with Ctrl-]).
Use only one UART reader at a time, and retain exclusive card-memory ownership:
no SDK workloads/allocations or OTA while Linux runs.

An October 6, 2026 user handoff booted the clean-source image on all four CPUs,
verified `uname -r` = `6.12.112-etsoc1-maxion`, `nproc` = `4` and online CPUs `0-3`,
then closed every capture/verification reader. Root `fuser` found no owners of
ttyUSB1/2/3. Linux was deliberately left running for the user, **not restored to
hello**. Evidence: `/var/lib/shelley/work/logs/mxlinux-user-session.V8uDaC/`.
This records that handoff, not a persistent lock or a guarantee of current state.

For the later native-IP user session, [SSH access](../../../doc/Maxion/MailboxPacketNativeSsh.md)
was added on October 11 without reboot: `sudo ssh-maxion` on esperanto-soc5.
That key-only, isolated development setup is runtime RAM state, not a default
initramfs service. Its original serial/control owner and exclusive-memory/
coordinated-shutdown requirements remain in force.

## What fixed the failures

### PLIC logical targets are not address-indexed contexts

`hwinc/pu_plic.h` names logical targets T0..T11, but their register blocks were
remapped (RTLMIN-3266). Generic OpenSBI and Linux PLIC drivers index the DT's
`interrupts-extended` by **register position**, not logical target number.

| Register context | Logical target | Wired interrupt |
|---|---|---|
| 0, 1 | T3, T2 | Maxion 0 S, M |
| 2, 3 | T5, T4 | Maxion 1 S, M |
| 4, 5 | T7, T6 | Maxion 2 S, M |
| 6, 7 | T9, T8 | Maxion 3 S, M |
| 32, 33 | T11, T10 | Master Minion S, M — do not touch |
| 64, 65 | T1, T0 | SP PLIC cascade — do not touch |

Linux's DT must therefore list **S0,M0,S1,M1,S2,M2,S3,M3**, with no dummy
SP contexts at the beginning. Context `n` has enables at `0x10002000 + n*0x80`
and threshold/claim at `0x10200000 + n*0x1000` / `+4`.

Confirmed against the user-provided local RTL tree
`/home/github/esperanto/esperantotech/esperanto/esperanto-soc/rtl/`:

* `ioshire/common/plic/ios_plic.v:176-200`: `pu_target_idx` remapping.
* `ioshire/pu/plic/pu_plic_intr_src.v:458`: UART1 is source 15.
* `ioshire/top/ioshire_top.v:3111-3113`: SP/Maxion/Minion target slices.
* `ioshire/maxshire/top/orig/maxshire_top.v:435-436`: even vector lanes
  become MEIP, odd lanes SEIP (logical target ordering, after the slice).
* `ioshire/maxshire/maxneigh/maxion/maxion.v:281-288`: individual core inputs.

Only wiring facts and file references are recorded here, not the proprietary RTL.
On silicon, source 15 routed to each CPU by changing Linux IRQ affinity, confirming
all four S-mode contexts. No new UART driver patch or M-mode forwarding is needed.

### Other required changes

* **stval sign extension (RTLMAX-617):** the first boot faulted in `copy_process`
  on `0000ffc600060000` instead of `ffffffc600060000`. Linux treated it as a user
  address and skipped the new-vmalloc-mapping retry. The dedicated kernel's
  `CONFIG_ERRATA_ESPERANTO_TVAL` sign-extends at trap entry; OpenSBI has the
  matching Maxion-specific mtval fix for misaligned-access emulation.
  This cannot reconstruct whether an address was originally noncanonical; it is
  not a complete security/isolation workaround. Do not enable it on other CPUs.
* **Shared PLIC priorities:** both firmware and Linux probe would otherwise
  rewrite every source's priority. The `esperanto,keep-priorities` patches preserve
  SP/MM sources while leaving Linux free to set UART1's priority when unmasking it.
* **One UART owner:** use `earlycon=sbi console=ttyS0,115200n8`, handing over from
  early printk to 8250_dw. `console=hvc0` is a tested polled fallback, but do not
  open hvc0 and ttyS0 together: they consume the same RX FIFO, and opening ttyS0
  can also program a different baud rate. Mixed-driver tests were misleading.
* **Warm restart UART state:** core reset does not reset PU UART1. BL2 START
  calls `SERIAL_init(PU_UART1)` so a prior Linux termios setting cannot corrupt
  the next stub/OpenSBI banner.

## Validation and remaining limits

Logs under `/var/lib/shelley/work/logs/`:

* `mxlinux-rtl1/`: corrected-DT ttyS0 shell, per-CPU affinity, UART IRQ counts on
  all four CPUs, CPU3 hotplug.
* `mxlinux-single/`: `maxcpus=1`, `nproc=1`, interrupt-driven shell.
* `mxlinux-smp-clean/`: clean Linux/OpenSBI source builds, no optional progress
  markers; four pinned loops pass. A 64 MiB random RAM file has the same MD5 when
  read by a process pinned to each CPU (a smoke check, not a coherency proof).
  IRQ affinity and CPU3 hotplug were repeated on this clean build.
* `mxlinux-restore-staged/`: host-staged hello restored all four harts after Linux;
  PVT readout has fault mask zero and `it_test_code_loading` passes all three tests.

Local DT regression check (both hello/Linux trees, including context order):

```sh
python3 -B test-dts.py
```

**Warm flash reload limitation:** `start --entry 0` after the clean Linux run
returned DM success but OpenSBI trapped during early startup
(`mcause=2`, `mepc=0x80042003f6`, log `mxlinux-restore/`). The cause is not established.
Do not use this as the Linux recovery recipe: host-staging the complete
`fw_payload.bin` succeeds. This does not change the previously verified cold flash
boot. Those validation runs ended with the host-staged hello, not Linux or the
failed reload. The later interactive handoff above deliberately left Linux running.

There is no low (<4 GiB) Linux RAM, so defconfig's SWIOTLB/GFP_DMA32 allocations
warn and fail. No DMA device is exercised by this port. Peripheral DMA, persistent
storage, Sv48, long-running stress, and safe concurrent SDK allocation
remain unvalidated. The kernel still includes some unused defconfig facilities.
Known hardware errata remain; this boot result does not establish general-purpose
OS isolation or production SMP reliability.

## Opt-in packet endpoint

The build now reproducibly installs a built-in platform-driver overlay and the
verbatim shared `et-common-libs` packet core; modules remain disabled. Network
and TUN support are available but no bridge/service is activated. The normal
Linux DTS still has no packet node and cannot probe PC-MX. The separate packet
DTS also requires a trusted, current firmware initialization/identity handoff
before even its first mailbox read; selecting that DTS alone is insufficient.
See [PacketDriver.md](PacketDriver.md) for build inputs, the bootstrap contract,
root-only packet API, raw time-counter diagnostic, and offline mock tests.
The October 10 [hardware run](../../../doc/Maxion/MailboxPacketHardwareQualification.md)
also qualified bidirectional packets and isolated IPv4 ping/UDP/TCP after the
corrected-timebase reboot (see
[`ClockValidation.md`](../../../doc/Maxion/ClockValidation.md)).
These bounded single-core results do not establish all ordering interleavings,
SMP safety or concurrent SDK allocation, or remove deployment/recovery gates.
`build-initramfs.sh` additionally accepts an explicit fourth `packet-tools-dir`
argument (or `PACKET_TOOLS_DIR`) to validate/package only the static RISC-V
`mxpctl`/`mxp-tun` executables. Without it the original archive/init recipe is
unchanged; installing tools starts no daemon/interface. See PacketDriver.md for
packaging tests, devtmpfs TUN availability, and the LIVE private bootstrap seed
contract. No boot seed or activated DT is part of an ordinary build.

### Optional native NIC

Raw fd/TUN operation remains the default. The read-only built-in boot parameters
`et_mx_packet.netdev=1` and optional `et_mx_packet.poll_us=250` select the shared
native kernel packet path (poll range50..10000us). It registers a point-to-point
raw-IP `mxp%d` interface, maximum MTU1500, using the unchanged core/ABI and the
same trusted bootstrap/deferred-entropy gates. No addresses/routes/services are
activated. The native helper is the sole pump; the raw delayed worker/FIFO and
userspace packet I/O are disabled. The root-only exclusive misc fd remains for
GET_INFO/QUIESCE; native raw read/write return EBUSY and poll is terminal-only.
Link-down is nonterminal, unlike one-way QUIESCE/fault/remove; teardown joins and
unregisters the helper before mappings/object release.

See [PacketDriver.md](PacketDriver.md) for mode/lifetime details and offline
frontend/overlay tests. Native behavior is not part of the earlier raw/TUN
hardware qualification; the separate
[native run](../../../doc/Maxion/MailboxPacketNativeNetdevQualification.md)
records two fresh one-CPU IPv4 sessions, measured goodput/CPU cost and safe
default-off handoff. This option grants no future hardware/deployment authorization
and does not relax bootstrap, seed secrecy, recovery or memory-ownership gates.
