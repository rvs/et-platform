# Mailbox packet implementation and qualification status

Work is on **`maxion`**. This records implementation progress against
[the plan](MailboxPacketImplementationPlan.md), not a claim of a working
silicon network link.

## Current boundary

The user authorized implementation and real hardware testing. However, the
ownership check found the user's `picocom` still attached to Maxion UART
`/dev/ttyUSB3` (PID 913654). It was not disconnected. No console was opened,
firmware flashed, module inserted/unloaded, card reset, mailbox accessed, or
network interface activated by this implementation work.

The card guard returned IDLE. Independent host inspection and a compile-only
build were performed over SSH; **IDLE did not override UART ownership**.
All device tests remain gated on handoff, exclusive memory ownership and the
reviewed recovery procedure. The historical Linux handoff does not establish
what firmware or guest is currently running.

## Implemented components

| Component | Source | Purpose |
|---|---|---|
| Shared protocol and core | `et-common-libs/include/transports/mxpacket/` | Fixed page layout, 32-bit I/O callbacks, CRC32C records, bounded rings, session handshake and fail-stop |
| Protocol tests | `et-common-libs/tests/mxpacket/` | Independent model, exhaustive wrap/length cases, concurrency and fault injection |
| Firmware | ServiceProcessorBL2 `driver/maxion_packet*.c` | Opt-in SRAM initialization, cold iATU independence checks, mapping, CRC-covered discovery and lifecycle |
| Host endpoint | `et-driver/et_packet*.{c,h}` | Existing PCI owner, dedicated UC mapping, privileged packet device and safe teardown |
| Guest endpoint | `src/Maxion/linux/packet-driver/` | Built-in platform driver with external bootstrap checks before page access |
| Guest integration | `src/Maxion/linux/` | Reproducible overlay, separate packet DT, optional static-tool initramfs packaging |
| Applications | `src/Maxion/packet/` | Packet tests, live bootstrap producer, raw timer sampling and an explicitly activated TUN bridge |

Paths in the last three rows are relative to `device-bootloaders`.
The original init does not start a bridge or configure networking.

The common [protocol contract](../../../et-common-libs/include/transports/mxpacket/protocol.md)
is the wire-format authority. Host and guest use the same code and fixed
192-byte diagnostic ioctl, not independent implementations of the ring.

Closing a packet fd preserves the kernel session. Explicit
`MXP_IOC_QUIESCE`/`mxpctl quiesce` is one-way local shutdown: stop/drain work,
wake waiters and stop packet MMIO before returning. It does not reset the
peer, clear the page, reinitialize indexes, or guarantee packet delivery.
Both endpoints and other accessors still require coordination before reset.

## Allocation decision

The prototype uses **BAR0 offset `0x7fffff000`, size 4096**, targeting
PC-MX `0x30001000`, with inbound iATU4. Existing BAR sizes, translations 0-3,
SP/MM queues and interrupts remain outside this allocation.

BAR2 enlargement was not selected: the saved ROM PCIe configuration establishes
its 16-KiB mask before BL2, so changing a BL2 constant would be insufficient.
No protected PCIe configuration artifact was changed.

The appended discovery descriptor is 64 bytes. Cross-compilation established
the actual existing DIR size as **352 bytes**, not the preliminary 360-byte
estimate: generic attributes 72, VQ attributes 24 and eight 32-byte regions.
The new total is **416 bytes**, still below the 512-byte metadata reservation.
Compile-time checks and realistic host-parser fixtures enforce this.

### What was observed on the actual PCIe host

Only host-kernel metadata was read; no BAR memory or device registers were
probed:

- Host architecture: x86-64; kernel
  `5.15.140-release-94a7f6a-81353a4`.
- Device: `0000:01:00.0`, existing driver `ET`.
- BAR0 resource: `0x4800000000..0x4fffffffff`, **32 GiB**.
- BAR2 resource: `0x40800000..0x40803fff`, **16 KiB**.
- Proposed page at that assignment would be
  `0x4ffffff000..0x4fffffffff`.
- The captured PAT list showed no mapping of that final page; the
  host-managed mapping ended at `0x4ffbe00000`. This is a snapshot,
  not a permanent reservation or proof of a device translation.

The implementation derives its address from the assigned resource, never
from the above observed physical base. Discovery, overlap and UC checks must
be repeated by the driver on the actual deployment.

### Capacity and recovery are still qualification gates

New primary historical integration configurations and generated controller
constants describe **six inbound / six outbound** regions, including 4-KiB
granularity. They are stronger evidence than the generic register map's 32
inbound definitions, but are not a verified match to the final 2019 PE0
release/card. Neither count is advertised as measured silicon capacity.

Local provenance, without copying proprietary contents:

- Archived `RTLMIN-644`, attachment
  `10236_et_pcie_1010218.txt`, configuration dated October 10, 2018;
  SHA-256 `7fb67c38c0a49c3ca85a2eaaf395a75f3645a1e70e0a2efbd42edf0c11db9a4a`.
- Archived `RTLMIN-780`, attachment
  `10138_esperanto_etsoc_dm4sx8_gen4_axi4.config.20190904.txt`;
  metadata dates it September 4, 2018 despite its filename.
- Older `legacy-projects/etsoc-test_kpfalzer/rtl/ip/synopsys/DWC_pcie_ctl/`
  generated constants. The matching final
  `10072019_release/.../PE0_DWC_pcie_ctl_cc_constants.svh` remains unavailable.

The baseline ROM configuration does not program/enable inbound0-3. Firmware
must nevertheless check the actual cold state before qualification. Candidate
independence is tested with translations disabled, **not by discovering
aliasing after corrupting an active mapping**. No retained mapping is adopted.

The first unknown MMIO load could itself hang before SP management/watchdog
startup. A bounded software polling loop cannot interrupt that load.
**An always-probing experimental flash image must not be deployed without an
independent, reviewed recovery route.** Keeping an old image file is not enough
if the running firmware can no longer accept OTA. Only the approved reset/
host-up recovery sequence may be assumed; no PMIC-off or JTAG fallback.

The experimental build therefore adds a **default-SKIP, one-boot SP-UART
interlock** before risky access: drain stale input, accept a fresh operator
nonce, then require an explicit reply to the current challenge. No persistent
flash flag or auto-retry is involved. An unarmed boot follows the ordinary
path without candidate/mailbox setup; an armed boot completes page setup before
Maxion release. Normal Vault behavior is unchanged. The mailbox initialization
identity uses the freshly host-CSPRNG-generated operator nonce accepted by the
current interlock, not a Vault dependency, timer or constant fallback. The
separate guest RNG seed is fresh secret entropy and is never derived from this
public initialization identity.

This is an operator interlock, not authentication; firmware cannot prove nonce
provenance or historical nonreuse. The operator must generate a fresh value for
each attempt and never replay a saved request. Its waits are bounded in
scheduler ticks, not independently calibrated wall time. The unarmed boot and
reset-without-arming recovery route still require **real-board qualification
before the first armed probe**. Software tests do not prove that recovery.

## Validation performed

All bus access in the following tests is mocked. These establish software
invariants, not PCIe/NoC visibility, timing, parity or atomicity on silicon.

- Shared core: **1,344,000** aligned-position/length/direction cases,
  **5,018** handshake schedules, **60,000** independent-model pressure
  operations and **40,000** concurrent bidirectional frames; ASan/UBSan pass.
- Host discovery: more than **66,000** checks, including actual 72-byte
  headers, complete attribute-size range, CRC corruption, resource bounds,
  overlap/WC/P2P exclusion, absence and duplicate capabilities.
- Actual host/guest frontend sources tested with mocked kernel/MMIO for
  whole-packet I/O, short-buffer/EFAULT retention, cancellation, full-TX RX
  progress, stale generation, firmware revocation, teardown and fd lifetime.
- Actual firmware initializer/mapping/control-flow sources tested for
  parity-before-read, disabled-region qualification/restoration, preserved
  legacy mappings, no premature discovery, unclaimed staging, late claims
  and propagated eviction failures. The final identity-source suite passes
  1,153 MMIO, 312 lifecycle, 146 arm/identity and 82 integrated STOP assertions,
  including disabled-Vault operation without mailbox crypto/DMA calls.
- Userspace executable tests cover binary echo/sweep/bursts/files, bounded
  TUN pumping with socket substitutes, timer messages, invalid inputs,
  live-bootstrap snapshot rejection and local quiesce. No real TUN interface
  was opened by these tests.
- Guest kernel and initramfs builds, DT regressions, static-RISC-V tool
  validation and packaging checks were run outside the saved baseline.

Independent review caught and resolved a handshake race: a peer could advance
from ACCEPT to UP and publish its first head between state and cursor reads.
The core now includes cursor sampling in the state-stability check.

A full host module also compiled **on esperanto-soc5 against its actual 5.15
headers**, without installation or loading. GCC9.4 produced a compiler-version
warning because that kernel was built with GCC11.4. Matching vermagic and a
successful build do not establish runtime compatibility; the saved baseline
module remains loaded.

The final retained host module is `host-native/et-soc1.ko`, SHA-256
`37b92aa76166442a153bfb33eefa1d0486d4ebc52c03efb63077e8834b522565`.
The final guest artifact manifest is `guest/out/SHA256SUMS`; it supersedes
earlier pre-QUIESCE images. Its kernel Image SHA-256 is
`ecdd0b1a256c7fa1ee77bbb1e1f7dcbca4fa04a9267fb8b45f0c9a84cdae12a2`,
and packet initramfs SHA-256 is
`6d47801b1d03ebb764243b2e1f665fa90ee18289babed39f1fece058cab9d47c`.
All are candidates, not deployment evidence.

## Reproduction and evidence

Read component guidance before building. Local-only test entrypoints include:

```sh
make -C et-common-libs/tests/mxpacket test sanitize
bash et-driver/tests/test-packet-host.sh
bash device-bootloaders/src/Maxion/linux/test-packet-frontend.sh
python3 -B device-bootloaders/src/Maxion/linux/test-dts.py
python3 -B device-bootloaders/src/Maxion/linux/test-initramfs.py
make -C device-bootloaders/src/Maxion/packet test test-sanitize
bash device-bootloaders/src/ServiceProcessorBL2/tests/maxion_packet/run.sh
```

Host-driver guidance is in `et-driver/README.md`; guest build/bootstrap
instructions are in [PacketDriver.md](../../src/Maxion/linux/PacketDriver.md);
tool commands are in [the packet-tools README](../../src/Maxion/packet/README.md).
Do not install a local 6.8 module on the actual 5.15 host.

Builds, logs and manifests are retained under
`/var/lib/shelley/work/mx-packet/`:

- `baseline/`: 139 preserved/hash-verified historical files.
- `abi/`, `host/`, `guest/`, `tools/`, `firmware/`: component evidence.
- `review/` and `code-review.md`: independent checks and resolved findings.
- `host-native/`: actual-host compile and resource/PAT metadata snapshots.
- `capability-audit.md`: detailed local source provenance and safety gates.
- `preflight/deployment-runbook.md`: operator preparation and rollback hazards.

Some reports are chronological; use each component's final manifest and source
hashes rather than a superseded initial build. Private generated boot seeds/DTs
must not be committed or printed into public logs.

## Remaining execution sequence

1. Obtain the UART handoff and recheck the guard, host connectivity, fd owners
   and exclusive SDK/update-memory ownership. Do not infer current guest or
   firmware state from the historical snapshot.
2. Review the final firmware recovery/arming gate and image packaging. Never
   flash the padded raw CMake `.bin` in place of a validated SP_BL2 image;
   preserve PMIC, BL1, PCIe configuration and training data.
3. Qualify the new host driver on legacy firmware before enabling the
   firmware feature. Keep existing management/MSI behavior intact.
4. Perform the separately bounded cold mapping and word-path qualification.
   Capture actual controller/readback/management-health evidence; stop on
   error, unsupported capacity, retained mappings or unexpected ownership.
5. Generate the guest bootstrap from **fresh live host OFFER diagnostics**,
   with a new private host-entropy seed; boot one Linux CPU. No static token,
   cached JSON, guessed PAGE_READY, or weakened RNG gate.
6. Run raw packet tests before IP. Then measure the guest timer against host
   monotonic time, validate quiesce/restart, and only afterward run isolated
   TUN ping/UDP/TCP and bounded performance/soak tests.

None of these steps has been marked complete by a mock or compile result.
Four-core safety, line-rate throughput, transparent recovery and coexistence
with ordinary SDK allocation remain outside the qualified scope.
