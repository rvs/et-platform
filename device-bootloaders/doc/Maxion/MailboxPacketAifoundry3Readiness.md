# aifoundry3: Maxion Linux/native-IP/SSH readiness

**Survey completed October 11, 2026, 17:20:31 PDT
(`2026-10-11T17:20:31-07:00`).** The user asked whether the working
[native Linux/SSH setup](MailboxPacketNativeSsh.md) could be replicated.

**Conclusion: a plausible port, not a ready or authorized deployment.**
The server has an ET-SoC-1 card, and a build-only native-capable host module
linked successfully against its exact kernel after two small API adaptations.
No Maxion Linux boot, packet session, ping or guest SSH was established there.
Deployment remains gated by shared-card ownership, firmware/bootstrap support,
console access and independent recovery.

The survey did **not** reset/retrain the card, flash firmware, load/unload a
module, alter clocks/TDP, stop a service, change networking or probe/map a BAR.
It did one bounded, locked firmware-revision getter and otherwise inspected
OS/filesystem metadata. A separate source/build directory was created; the
installed driver/DKMS registration were not changed. The working
esperanto-soc5 session was not touched.

## Observed target

| Item | Observation |
|---|---|
| Access | Root SSH to `aifoundry3` works |
| Host | Ubuntu 24.04.5 LTS, x86_64 |
| Running kernel | `7.0.0-34-generic` |
| Card | PCI `0000:02:00.0`, vendor/device `1e0a:eb01`, bound to `ET` |
| Link | Cached sysfs reports 16.0 GT/s, width8 |
| BAR0 resource | Host range `0x6000000000–0x67ffffffff`: 32 GiB aperture |
| Installed module | et-soc1 0.20.0, source version `47D26A305A0428B29FB7FC4` |
| Native endpoint | No `/dev/et0_mx_packet`; installed module has no `mx_packet*` parameters |
| Build tools | Exact running-kernel headers and matching GCC13.3 available |
| Services | `etsoc1-demo` and `etsoc1-chatbot` active/running |
| Board policy | `et-board-clock-guard` active/exited; its existing policy is Minion600/NoC400 MHz, software TDP0 |
| Card owners | `et-who --check` returned0 at the sampled times; this is **not** a reservation |
| Console/programmer | No visible ttyUSB/ttyACM devices or FTDI/SEGGER/Atmel probe in the surveyed USB inventory |

The BAR resource is address/size metadata, **not a BAR read**, DRAM-size
measurement, proof of the new mailbox allocation or mapping qualification.
The visible `/dev/mtd0` is the host's **32-MiB BIOS SPI flash**, not the card's
flash or a recovery programmer. No MTD content was read. Console/recovery
equipment on another machine or controlled by the lab administrator remains
unknown; absence from this SSH session is not proof it does not exist.

This SSH session has a separate mount namespace from PID1 and sees `/` and
`/run` read-only, while `/home` and its private `/tmp` view are writable.
The standard `/root`/`/usr/local/bin`/`ip netns add` installation recipe cannot
simply be replayed. Use administrator-approved paths and namespace management;
do not bypass the session restrictions by remounting or entering PID1's mounts.

## Firmware evidence and limits

The single `DM_CMD_GET_MODULE_FIRMWARE_REVISIONS` request succeeded:

- Firmware release1.4.0.
- BL1/BL2 0.22.0.
- PMIC1.5.0.
- Master Minion0.25.1.

The query used the existing read-only-opened card lock, a no-holder check,
an outer nine-second timeout and a bounded management invocation. No
firmware-boot-status request, trace extraction, Maxion-control command or
mailbox-discovery probe was sent.

The staged image's existing manifest identifies the October7 thermal image,
source `89e1b4f`, **production BL2**, and a per-card PMIC1.5.0/e722 fail-safe
guard. That is a **staged-file receipt**, not a readback/hash of active flash.
The live version numbers are consistent with that history, but do not attest
every active firmware byte or prove that Maxion/mailbox support exists.
No evidence established the required reviewed Linux/packet firmware and
fresh one-boot ARM/bootstrap capability.

Do not copy the dev card's complete flash image to this card. A future image
needs a reviewed target-specific assembly preserving this card's configuration,
DRAM/board data and PMIC safety, plus a tested rollback/recovery plan.

## Exact-kernel compile probe, not a driver installation

A source archive of `dc65775`'s driver and shared mxpacket headers was built
in a fresh, root-owned directory with `nice -n 19`, `make -j2`, the exact
`7.0.0-34-generic` headers and `x86_64-linux-gnu-gcc-13`.

The original source failed at `asm/unaligned.h`. A header-only probe then
failed at the removed `no_llseek` identifier. Only the isolated build copy
was adapted:

```diff
-#include <asm/unaligned.h>
+#include <linux/unaligned.h>
-       .llseek = no_llseek,
+       .llseek = NULL,
```

The existing `nonseekable_open()` remains. The prior Linux6.8 headers define
`no_llseek` as NULL. These observations support the narrow compile adaptation;
they are not new runtime/lifecycle qualification. A production compatibility
change still needs version-appropriate headers and regression checks for the
already qualified Linux5.15 host. The unconditional build-probe header change
must not be blindly applied to that older build.

With both adaptations, the module linked successfully with matching vermagic
and the expected native opt-in parameters. Existing legacy stack-frame
warnings and skipped BTF generation due to unavailable `vmlinux` are recorded.
The module was **never installed, loaded or attached to hardware**.

- Build-only module SHA-256:
  `1d500e44cc7a5a0eef351fb7aa798ce45a7ffd6036430efe9b5aa3232f659b6a`.
- Installed `.ko.zst` SHA-256, unchanged before/after:
  `dd1e895649326d8467204ed09b0d6368c15832b51ea3b1c447519d88d4db88ca`.
- Isolated remote directory:
  `/home/shared/maxion-native-survey.4AdAnr/`.

The repository's production driver/core/helper files remain unchanged.
Successful compilation does not establish PCIe/NoC ordering, memory ownership,
entropy/bootstrap correctness or safe fault/reset behavior on this card.

## What is needed before activation

1. **Administrator-approved exclusive use**, including stopping/isolating
   the demo, chatbot and other SDK allocators. The lab normally limits device
   holds to ten seconds and reserves firmware/driver/clock/reset changes to
   its administrator. A long-lived Linux session needs an explicit exception;
   an idle `et-who` snapshot is insufficient.
2. **Verified SP/Maxion console and independent recovery access.** The current
   procedure uses the SP UART for the fresh one-boot arm and Maxion UART for
   boot validation, trusted key pinning and retained-fd guest fencing.
   Without that access, an alternative boot/control path is a new reviewed
   implementation, not permission to bypass the arm or probe unknown MMIO.
3. **Reviewed target firmware and exact-kernel driver**, with preserved PMIC/
   board data, default-off behavior and administrator-controlled cold reset.
   Existing tools hardcode esperanto-soc5/UART paths in places; adapt explicit
   host, card/BDF, console and storage parameters before use.
4. **Fresh private bootstrap and bounded bring-up**: one Linux CPU, validated
   memory layout/timer, isolated peer-only networking, no concurrent SDK use,
   retained controls, then ping and key-only SSH with fresh keys. Reuse the
   qualified artifacts where justified, never old activated DTs, seeds or keys.

Keep the board's existing clock/thermal policy and coordinate its reapplication
after any future administrator reset. No such change occurred in this survey.

## Evidence and final state

Public evidence:
`/var/lib/shelley/work/mx-packet/aifoundry3-survey-20261011.cl7EXC/`
(pointer `current-aifoundry3-survey`), including `host-inventory.log`,
`ownership-and-recovery.log`, `safety-and-firmware-receipts.log`,
`firmware-revisions.*`, all three build attempts and patch under `target-build/`,
and `final-state.log`.

At the final timestamp the installed module hash/source version were unchanged,
the card remained ET-bound at Gen4 x8, both demo/chatbot services were still
running, the clock service remained active/exited, and no packet endpoint had
been introduced. Build outputs were left as **build-only evidence**, not an
invitation to load them outside the lab's maintenance process.
