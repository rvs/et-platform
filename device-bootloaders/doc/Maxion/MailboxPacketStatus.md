# Mailbox packet implementation and qualification status

Work is on **`maxion`**. This records implementation progress against
[the plan](MailboxPacketImplementationPlan.md). The October 10, 2026 operator
run now provides **bounded, one-board, single-Linux-CPU packet and isolated IP
qualification**, not production or all-card silicon certification. See
[the hardware qualification report](MailboxPacketHardwareQualification.md)
for compatibility, artifacts, raw evidence locators and limits.

The subsequent [verified streaming bandwidth measurements](MailboxPacketBandwidth.md)
cover raw packets and TCP, each one-way direction and equal-volume duplex.
That separate run completed all 18 pairs and a clean unarmed/stopped handoff
on October 10, 2026 at 10:58:24 PDT. Its application-goodput numbers are not
PCIe bus-capacity measurements.

The later [performance and integrity follow-up](MailboxPacketPerformance.md)
qualifies the CRC32C table implementation, bounded demand receive and explicit
adaptive bridge polling. It preserves the wire ABI, every integrity/generation
check and all MMIO ordering/completion fences. The bridge's original default
pacing remains available; the tested fast setting is `--active-poll-us 250` on
both endpoints, using the isolated-network procedure and matching new drivers.

That follow-up ended **October 10, 2026 at 13:52:56 PDT** with both endpoints
fenced, Maxion stopped, an unarmed/default-SKIP cold boot, packet feature `N`,
no packet endpoint, unchanged primary networking and a real PCIe SDK
code-loading **3/3 PASS**. The tested host module is now `a1e16…` (default off),
with its prior installed module preserved; DKMS source registration was not
changed. This supersedes the older handoff's installed-module snapshot below,
not its historical evidence. See the report for exact artifacts, rejected
experiments, finite measurement limits and cleanup evidence.

The subsequent [native IP netdev implementation](MailboxPacketNativeNetdev.md)
adds opt-in host and guest kernel network interfaces, bypassing the userspace
TUN bridge while retaining the unchanged v1 core and default raw mode.
After initial offline testing, its separately authorized
[hardware qualification](MailboxPacketNativeNetdevQualification.md) passed
two fresh single-CPU IPv4 boots, 144 MiB of verified TCP traffic, administrative
and control-fd lifecycle tests, and bounded retained-fd PCI unbind.
The last operator confirmation is **October 10, 2026 at 18:14:12 PDT**:
Maxion stopped, unarmed/default-SKIP, both opt-ins `N`, no packet/native endpoint,
SDK code-loading 3/3 PASS, unchanged primary networking and free UARTs.
The tested native-capable host module `d44f202…` is installed default off;
`a1e16…` is backed up, firmware/DKMS source registration unchanged.
See that report for exact artifacts, high idle-poll CPU cost and limits.
Earlier qualified sources/artifacts remain preserved.

**Subsequent user-requested live session, October 10, 2026 at 22:10:38 PDT:**
Maxion Linux was freshly booted and **left running** with native IPv4:
guest `192.0.2.2` → host `192.0.2.1` in host namespace `maxion-user`.
Both-direction ping passed, primary host networking was unchanged, and UART
readers were released. The host native/packet parameters are now `Y/Y` for this
binding; retained control owners remain available for coordinated fencing.
The [user-session handoff](MailboxPacketNativeUserSession.md) has console,
ping and shutdown instructions. **No SDK allocation, OTA, reset or competing
boot while this session owns card memory.** Earlier stopped-state snapshots
above are historical, not the state left by this later request.

**October 11, 2026 at 11:37:27 PDT:** [key-only SSH](MailboxPacketNativeSsh.md)
was added to that same live session, without reboot or packet/kernel changes.
`sudo ssh-maxion` on esperanto-soc5 provides an authenticated shell and command
execution through the existing isolated link. Interactive PTY, negative auth/
forwarding checks and a small legacy-SCP roundtrip passed; both packet controls
remain retained and healthy. Linux/SSH were left running for the user.

**October 11, 2026, 17:20:31 PDT: aifoundry3 feasibility survey.**
The [readiness report](MailboxPacketAifoundry3Readiness.md) records an exact
Linux7 build-only probe and the remaining ownership/firmware/console/recovery
gates. No module was loaded and no card, firmware, service or networking
configuration was changed there. This is not a second hardware qualification.

**October 11, 2026, 17:38:33 PDT: aifoundry1 cards 0 and 1 surveyed.**
The [two-card readiness report](MailboxPacketAifoundry1Readiness.md) records
bounded revision/memory getters and another Linux7 build-only PASS. Card 0
reports 32 GB; card 1 reports 16 GB and cannot use the current high Linux RAM
window unchanged. Shared-driver maintenance affects both cards. No deployment
was performed; firmware, ownership and console/recovery gates remain.

**October 11, 2026, 18:31:53 PDT: user-authorized card-0 preparation.**
The [preparation handoff](MailboxPacketAifoundry1Card0Preparation.md) records
the exact-kernel driver build, new exact-BDF packet selector, target-specific
firmware candidate and destination-verified staging. No driver/firmware/service
activation occurred: verified SP/Maxion console and independent recovery access
are still missing. Both cards and the original soc5 session were left unchanged.

**Subsequent October 11 direction: UART-free provisioning and operation.**
The [headless plan](MailboxPacketHeadlessPlan.md) records the source-reviewed
replacement for the current SP-UART arm and guest serial-shell workflow.
UART is not an inherent SSH/boot requirement. One-use host-controlled activation,
autonomous private SSH initramfs, host lifecycle refresh and packet-independent
shutdown receipts still need implementation and qualification; existing staged
artifacts were not relabeled as headless or deployed.

**October 12, 2026, 07:58:50 PDT: authorized soc5 hardware checks.**
The [headless-readiness report](MailboxPacketSoc5HeadlessReadiness.md) records
3/3 successful management STATUS samples and EPIPE rejection of a new open
on the retired packet endpoint, without UART, reset, staging or driver changes.
The separate 9front bring-up had already cleanly ended Linux/SSH on October 11
and left its RAM-root guest running. That guest was not disturbed. The old
SSH/user-session instructions are now explicitly historical. This run is not
a fresh Linux/SSH or UART-free boot qualification; implementation and an
intentional handoff from 9front remain necessary.

## Qualification boundary — completed October 10, 2026, 10:13:20 PDT

The earlier `picocom` ownership block is historical, not the current outcome.
The sole hardware operator (parent) received authorization to terminate that
attachment, reset to the production baseline, qualify the new driver on legacy
firmware, deploy the BL2-only experimental image, and perform two fresh armed
boots. This documentation update uses **public local evidence only**; it performs
no SSH, UART, guard, reset, flash, endpoint or network operation and reads no
private bootstrap environments or seed-bearing directories.

Completed operator evidence includes unarmed boot/STOP recovery, cold iATU4
independence and page initialization, fresh UP/UP sessions, all packet lengths
1–1500 and bounded pressure in both directions on both boots, real API gates
on both architectures, corrected-clock sleep validation, and isolated TUN
ping/UDP/TCP with cleanup and unchanged host root networking. The final
10,000 x 1500-byte echo soak passed with both exit 0 receipts and matching
15,000,000-byte totals each way. Post-traffic management revision query passed
while the guest kernel remained UP; boot2 then passed both local quiesces,
host same-fd repeat/idempotence and DM STOP (status 0, cores stopped).

The parent confirmed the qualification-phase handoff **as of October 10, 2026,
10:13:20 PDT (`2026-10-10T10:13:20-07:00`)**: final unarmed reset/default-SKIP
boot, host-up, successful STOP with all Maxion core bits stopped, packet driver
default-off (`N`) and no endpoint, successful management boot-status query,
actual PCIe SDK code-loading smoke (all three tests passed, exit 0), test
namespaces/owners absent and all four UARTs free.

**No firmware or old-module rollback was performed:** experimental BL2
`e9495ec` remains installed with default-SKIP, and the new `37b92…` host module
remains installed with its packet feature off; old artifact backups remain
with the operator. The parent confirmed fresh boot2 private wrapper/DTB cleanup
and restoration of the original pre-maintenance staging DTB with mode 0600.
The first final capture invocation was rejected before ports/reset on invalid
duration; the corrected capture-only duration was 180 seconds, not a hardware
fault. This is a timestamped historical handoff, **not a claim about live state
after that time**. Any later rearming/bandwidth session is separate; its results
are not claimed here.

## Implemented components

| Component | Source | Purpose |
|---|---|---|
| Shared protocol and core | `et-common-libs/include/transports/mxpacket/` | Fixed page layout, 32-bit I/O callbacks, CRC32C records, bounded rings, session handshake and fail-stop |
| Protocol tests | `et-common-libs/tests/mxpacket/` | Independent model, exhaustive wrap/length cases, concurrency and fault injection |
| Firmware | ServiceProcessorBL2 `driver/maxion_packet*.c` | Opt-in SRAM initialization, cold iATU independence checks, mapping, CRC-covered discovery and lifecycle |
| Host endpoint | `et-driver/et_packet*.{c,h}` | Existing PCI owner, dedicated UC mapping, privileged packet device and safe teardown |
| Guest endpoint | `src/Maxion/linux/packet-driver/` | Built-in platform driver with external bootstrap checks before page access |
| Guest integration | `src/Maxion/linux/` | Reproducible overlay, separate packet DT, optional static-tool initramfs packaging |
| Native IP frontend | Shared `transports/mxpacket/netdev.h`, host/guest opt-ins | Bounded kernel packet pump, raw-IP netdev/control fd; bounded single-board/one-CPU IPv4 qualification |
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

### Initial host inspection (before the physical run)

The initial inspection read only host-kernel metadata, without BAR/register
probing. The later authorized physical results are recorded separately:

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

### Capacity provenance and recovery limits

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

The baseline ROM configuration does not program/enable inbound 0–3. The
October 10 armed boots passed the firmware cold-disabled independence check
for candidate iATU4 and preserved mappings 0–3. This establishes that candidate
on this board, **not six measured regions or a universal capacity result**.
Candidate independence is tested with translations disabled, not by discovering
aliasing after corrupting an active mapping. No retained mapping is adopted.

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
scheduler ticks, not independently calibrated wall time. The operator qualified
unarmed boot and management STOP before the first armed probe, then coordinated
boot1 shutdown and a second cold boot. Those are real-board results, not mock
evidence. Final post-soak reset without arming, host-up, STOP and handoff checks
also passed in the timestamped qualification phase. Recovery remains an
externally coordinated operation, not transparent session restart.

## Offline validation and retained build evidence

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
headers**, as an initial compile-only check. GCC9.4 produced a compiler-version
warning because that kernel was built with GCC11.4. Matching vermagic and a
successful build alone do not establish runtime compatibility. The later
operator run loaded and tested the new module; the saved baseline is not
asserted to be the currently loaded module.

The final retained host module is `host-native/et-soc1.ko`, SHA-256
`37b92aa76166442a153bfb33eefa1d0486d4ebc52c03efb63077e8834b522565`.
The final guest artifact manifest is `guest/out/SHA256SUMS`; it supersedes
earlier pre-QUIESCE images. Its kernel Image SHA-256 is
`ecdd0b1a256c7fa1ee77bbb1e1f7dcbca4fa04a9267fb8b45f0c9a84cdae12a2`,
and packet initramfs SHA-256 is
`6d47801b1d03ebb764243b2e1f665fa90ee18289babed39f1fece058cab9d47c`.
These hashes/manifest are retained build evidence, not by themselves deployment
or runtime attestation. Physical outcomes are supported by the separate run
logs in the hardware report. Static unattested DTBs are never bootstrap inputs.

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

## Physical run completion and remaining qualification limits

The public evidence root is
`/var/lib/shelley/work/mx-packet/hw-20261010.AkGbdi/`.
The [hardware report](MailboxPacketHardwareQualification.md) distinguishes
packaging checks, mock counts and actual receipts, including the production
baseline and preserved flash regions. The production boot-counter fixes remain
in experimental BL2 `e9495ec`; the measured 9,330,000-Hz DT timebase is now
canonical at `57ba7a8`. This report does not edit or supersede the separately
owned [clock report](ClockValidation.md) or packet-tool guidance.

Final qualification-phase receipts include `boot2-soak-*`, both boot2 local
fences/STOP, `final-unarmed-{host-up-stop,health}.log`,
`final-sdk-code-loading.log`, `final-handoff.log` and
`final-local-handoff.log`. All phases are supported by their own physical
receipts, not inferred from an earlier boot or a mocked test. The SDK smoke ran
after packet shutdown with Maxion stopped; it is **not simultaneous SDK/Linux
coexistence**.

Broader restart/failure-injection, independent word-pattern/adjacent-word
diagnostics, full atomicity/ordering, all-card capacity, SMP, detailed bandwidth/
CPU/latency qualification and SDK coexistence remain separate work. The plan's
entire steps 6–10 are not closed by the bounded tests recorded here.

The observed packet/IP development link is usable within the tested single-core,
exclusive-memory envelope. It does not qualify four-core safety, line-rate
throughput, transparent recovery, ordinary SDK allocation coexistence or
production deployment. Fresh live-OFFER bootstrap, private independent entropy,
one-use identities and coordinated maintenance remain mandatory.
