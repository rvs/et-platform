# Maxion mailbox packet link: implementation plan

**Execution update, October 10, 2026:** the implementation and bounded
single-card/single-CPU packet/IP qualification are complete; see
[hardware results](MailboxPacketHardwareQualification.md) and the subsequent
[streaming bandwidth measurements](MailboxPacketBandwidth.md).
The later [performance/integrity follow-up](MailboxPacketPerformance.md)
also completed real-hardware comparisons, stress and safe handoff at
13:52:56 PDT. It adds identical CRC32C table evaluation, one-record demand RX
and opt-in adaptive TUN polling without changing the wire ABI or weakening
validation, retention, ordering or shutdown guarantees. Larger storage and
notifications remain separate work. The subsequent
[native-netdev prototype](MailboxPacketNativeNetdev.md) is implemented opt-in
on both endpoints; after offline testing, its
[separate hardware run](MailboxPacketNativeNetdevQualification.md) qualified
bounded one-board/one-CPU IPv4 operation and a default-off/stopped handoff.
The [next-performance proposal](MailboxPacketPerformanceNext.md) ranks these
larger changes and records an offline I/O-operation census; it is not an
implementation, qualification result or authorization for hardware access.
This plan is not automatic authorization to deploy or access hardware.
All implementation and documentation work in this repository belongs on
**`maxion`**.

Implementation progress, evidence and remaining qualification limits are recorded in
[MailboxPacketStatus.md](MailboxPacketStatus.md).

At plan inception, the checkout was switched to `maxion` with only two
research-document commits brought over from `thermals`: `c464e93` and
`cd94a0b`; the bring-up baseline was `e3d498c` plus those documents.
Subsequent commits implement this plan and preserve the deployed boot-counter
fix (`e9495ec`). No thermal-feature implementation was merged.

Design/evidence:
[mailbox transport proposal](MailboxPacketTransport.md),
[coherency audit](CacheCoherencyFeasibility.md),
[Linux integration guidance](../../src/Maxion/linux/README.md), and
[clock validation](ClockValidation.md).

## Goal and deliberate limits

The **first usable milestone is a packet read/write/poll API between the
PCIe host and Maxion Linux**, carrying packets of 1 through 1500 bytes in
both directions. IP networking is the next layer, not a prerequisite for
proving the mailbox.

Use the 4-KiB PC-MX SRAM page: 512 bytes of control and two 1792-byte data
rings, with 32-byte record headers and four-byte alignment. Begin with
polling and one Linux CPU. Keep cached DDR sharing, DMA, new IRQs, virtio,
SCP payload pools, Ethernet bridging and production SMP qualification out
of v1.

The steps below describe future deliverables and acceptance checks.
**None of the builds, tests, deployments or code changes is performed by
writing this plan.**

## Before implementation: preserve the working baseline

- Record source revisions, build commands, toolchain versions and hashes
  of the known-good firmware, OpenSBI, kernel, initramfs and actual Linux
  boot DTB. The retained handoff is
  `/var/lib/shelley/work/logs/mxlinux-user-session.V8uDaC/`.
  Its `linux.dtb` is not the hello payload's `etsoc1-maxion.dtb`.
- Keep known-good artifacts immutable and build new artifacts separately.
  Do not overwrite `/tmp/mx/repro` inputs/results used as evidence.
- Preserve unrelated changes; stage explicit files and make independently
  reviewable commits on `maxion`. Do not modify a sibling repository or
  change its branch implicitly.
- Prepare a deployment/rollback runbook, not an automatically executing
  script. A historical successful boot does not establish the current
  board, firmware, driver or UART state.

## 1. Resolve allocation and host exposure

**Work**

- Confirm implemented, available inbound iATU capacity from authoritative
  controller configuration. Generated region-4 definitions alone do not
  establish silicon capacity or present ownership.
- Reserve PC-MX explicitly across firmware, host driver and guest. Record
  who may initialize it and what boot/maintenance paths may clear it.
- Prefer an append-only BAR2 mapping at offset `0x4000`, increasing its
  aperture from 16 to 32 KiB while preserving existing offsets.
  First establish where the BAR mask will actually be programmed:
  `PCIe_init(true)` can reuse the ROM-established link and skip the
  initialization path that sets BAR sizes. A BL2 size-constant change alone
  is not sufficient. Identify the controlled early-configuration and
  re-enumeration path before selecting this option.
- If that resource change is unacceptable, review the bounded BAR0-tail
  alternative instead. Both alternatives need another inbound translation;
  the alternative is not a workaround for insufficient iATU capacity.
  Exclude WC aliases and host-managed/P2P coverage of the selected page.
- Specify versioned discovery through an already-safe interface. Neither
  host nor guest should discover support by probing uninitialized or
  currently unmapped mailbox storage.
- Decide firmware/host compatibility policy, including feature-disabled
  behavior and safe rejection of unsupported combinations.

**Exit:** a reviewed allocation/mapping/discovery decision, including
initialization ownership. If authoritative capacity evidence is unavailable,
propose a separately approved capability-validation session; do not quietly
turn this into register probing. Such probing is not assumed read-only.
Offline ABI/model work may proceed, but mapping-enabled deployment is gated.

## 2. Freeze the wire ABI and lifecycle

**Work**

- Specify every control word, offset, byte order and writer. Keep host-owned
  and guest-owned fields distinct; publish with aligned 32-bit scalar I/O.
- Fix the 32-byte packet header, length/type/sequence/session fields,
  integrity-check definition, initialized padding and feature negotiation.
- Specify bounded offsets modulo 1792, the four-byte empty/full gap,
  split-span wrap, complete-record publication and full-queue backpressure.
- Define packet API behavior for zero-length/oversized writes, short receive
  buffers, nonblocking operation, peer loss and protocol faults. No partial
  packet writes or silent truncation. Successful send means **enqueued**,
  not guaranteed delivered across a reset.
  Include poll error/hangup wakeups, cancellation of blocked calls,
  bounded shutdown and disposal of old-session local queues.
- Define payload-before-head and copy-before-tail ordering, exact I/O
  accessors/barriers and safe posted-write completion/readback points for
  each side. Do not substitute ordinary shared-RAM acquire/release for
  device-I/O ordering.
- Make firmware the sole **full-page initializer**, with parity-valid
  initialization before either peer accesses the page. Specify the boot
  ordering and readiness mechanism independently of the page being ready.
  Distinguish PAGE_INITIALIZED, HOST_MAPPING_READY and SESSION_UP; a stale
  READY word or an enabled DT node is not sufficient bootstrap evidence.
- Define per-peer boot identities, session negotiation and
  DOWN/NEGOTIATING/UP/QUIESCING/FAULT transitions. No index reset while
  either side can still access the old session. An epoch does not drain
  posted writes.
- Prefer fail-stop plus coordinated reinitialization over transparent
  crash recovery in v1. A daemon reopening the device must not clear SRAM.

**Exit:** one reviewed ABI/lifecycle document and shared test vectors.
Every writable word has exactly one active owner, including during startup
and recovery; peers reject incompatible versions before using packet data.

## 3. Implement and test the queue logic offline

**Work**

- Separate portable record/ring logic from host and guest MMIO backends.
  Reuse suitable existing circular-buffer ideas, not Minion/SP-specific
  memory helpers or the active management queues.
- Test the actual portable implementation against an independent model.
- Cover all word-aligned start positions, payload lengths 1-1500, odd
  lengths/padding, wrapped headers and payloads, empty/full transitions,
  simultaneous bidirectional pressure and delayed credit return.
- Inject invalid lengths, offsets, alignment, versions, sessions and
  integrity values. Test sequence rollover independently of ring offsets.
  Verify bounds before any access and preserve queued data on short reads.
- Use fake I/O hooks to delay writes and distinguish issue, visibility,
  publication and credit release. Verify that the implementation invokes
  its completion hooks in the required order.
- Test peer restart, client cancellation and bounded buffering. Use
  sanitizers where supported.

**Exit / milestone A:** deterministic model/unit tests pass with no
out-of-bounds access or accepted partial/stale records. This proves software
invariants, **not real PCIe/NoC ordering**.

## 4. Add opt-in firmware support

**Work**

- Add the reviewed iATU mapping and BAR/discovery changes behind an explicit
  feature gate. Keep the legacy configuration intact when disabled.
- Establish early full-page initialization and readiness publication.
  In the current BL2 flow, early `PCIe_init()` precedes `Maxion_Boot()`,
  but `pcie_enable_link()`/iATU programming follows it. Initialize and
  complete PC-MX writes before Maxion release; expose it to the host later.
  Do not block firmware boot waiting for a host mapping it has not enabled.
  Cover cold/FAST_BOOT/test paths and retained mappings on firmware restart.
  Neither the conditional BL1 clear nor `Maxion_Clear_Boot_Status()` is
  the new initializer: the latter clears only 512 bytes of separate MX-SP.
- Integrate Maxion start/stop and firmware reset paths with the agreed
  quiescence/ownership protocol. Do not clear an active page as a convenient
  side effect of an unrelated management operation.
- Keep all existing PC-SP/PC-MM offsets, queue ownership and notifications
  intact. Firmware remains the iATU owner.
- Build feature-on/off images and inspect layouts/discovery without
  flashing either.

Likely integration points are ServiceProcessorBL2
`driver/pcie_configuration.c`, `include/config/mgmt_build_config.h`,
`config/dir_regs.c` and the Maxion boot/control paths.

**Exit:** reproducible opt-in artifacts, reviewed startup/reset sequencing
and compatibility checks. No deployed resource change yet.

## 5. Add host and guest packet endpoints

Implement these as separate reviewable changes:

### Host

- Extend the existing `et-driver` owner; do not replace its PCI binding.
- Validate capability/version, assigned BAR bounds and mailbox readiness
  before access. Use a dedicated non-WC mapping of the agreed window.
  Reject an undersized resource rather than continuing after a warning.
  Complete ordinary PCI memory/MSI startup before waiting for packet
  readiness; the existing firmware link-enable path waits for that setup.
- Add packet read/write/poll, bounded local buffers, diagnostics and a
  single active transport owner. Existing management/operations clients
  must remain separate from the new packet endpoint.
  Restrict endpoint access to the approved owner; do not create a
  world-writable device exposing guest/host packet injection.
- Stop workers and coordinate/drain accesses before unmapping or device
  removal. Do not expose arbitrary BAR access or depend on relaxing
  lockdown/strict-IOMEM protections.

### Guest

- Add a small **built-in platform driver**, DT description and matching
  packet API, with explicit 32-bit I/O operations.
- Integrate patches/configuration through `src/Maxion/linux/` rather than
  editing only a disposable external kernel tree.
- Keep modules disabled if unnecessary. Prepare the network/TUN config
  and test utilities for later use, but leave the bridge inactive.
- Require the firmware/readiness contract before probing the page; an
  enabled DT node alone is not proof that old firmware initialized it.
- Verify guest MMIO resource ownership and OpenSBI/PMP access permissions.
- Preserve UART/PLIC handling and the existing memory layout, while
  retaining explicit exclusive ownership of all Linux/firmware/DT/initrd
  storage; those locations are not all reserved from SDK/update allocation.
  Do not introduce DMA allocations for this CPU-copy transport.

Both endpoints must service receive traffic and credit updates even while
their transmit queue is full. Inspect generated access code and resolved
Kconfig/DT outputs; do not assume a generic copy helper preserves the
initial word-only envelope.

**Exit:** reproducible host/guest builds, API and mocked-backend tests,
feature-absent behavior, cleanup checks and a console-capable fallback
image. There is still no claim that the hardware path works.

## Hardware authorization boundary

**Steps 6-10 require a separately approved maintenance/test window.**
The same boundary applies to any earlier hardware capability check.

- Obtain the user's explicit UART handoff and exclusive card ownership.
  No competing reader, SDK allocation/workload or concurrent updater.
- Before authorized card access, the existing
  `/var/lib/shelley/work/mx-out/other-busy.sh` guard must report IDLE.
  The guard itself uses SSH: do not run it during planning/offline work.
  IDLE is not a memory reservation or complete ownership guarantee.
- Quiesce and stop Linux before OTA; its OpenSBI/DTB/RAM footprint overlaps
  SDK/update-managed storage. Preserve staged recovery artifacts.
- Use only approved reset/recovery: `et-pmic rsoc`, then `et-host-up`
  before any DM commands after reset. Never PMIC-off or soft-poweroff soc5.
- Treat BAR resizing as a planned enumeration/resource-assignment change,
  not an in-place edit of the live mapping.
- Set test duration, stop conditions, evidence directory and restoration
  target before starting. A failed prerequisite stops the sequence;
  nothing below authorizes automatic retries or repeated card resets.

## 6. Prove the physical word-access path first

**Work**

- Deploy in the reviewed compatibility order. Establish the new host
  driver's legacy-firmware behavior before enabling the firmware feature.
- After the planned firmware/resource transition, verify actual BAR
  assignment, discovery, normal driver/MSI initialization and management
  health before new mailbox accesses.
- Boot the guest with **one Linux CPU** (`maxcpus=1`), not merely a worker
  pinned to CPU0 while the other Linux CPUs remain active.
  Record secondary-hart state: they remain under OpenSBI ownership, not
  necessarily held in reset. Do not hotplug them during v1 qualification.
- In an exclusive diagnostic mode with packet workers disabled, test only
  the agreed, initialized mailbox area: host-to-guest word patterns, reverse
  patterns, adjacent-word preservation and alternating publication values.
  Assign diagnostic words to individual writers and leave live bootstrap
  and session controls intact.
- Check acknowledgements/readbacks and the visibility of data before its
  publication. Use host monotonic timing and retain failures/counters.
  Judge early deadlines against host time; guest timeout durations remain
  unqualified until the clock work in step 8.
- Do not explore unaligned accesses, wider bursts, unknown registers or
  neighboring mailboxes as part of this test.

**Exit / milestone B:** both peers observe the same SRAM contents through
the chosen mapping, with no observed word tearing, parity/access failures
or ordering violations in the bounded test. This is qualification evidence,
not a formal atomicity proof. Stop here if it fails.

## 7. Prove the packet API without IP

**Work**

- Run binary packet echo and independent streams in both directions.
  Include every payload length 1-1500, random contents and repeated wrap.
- Exercise full queues, a slow reader, simultaneous transmit pressure,
  nonblocking send/receive, poll readiness and bounded CPU use while idle.
- Compare sequences, integrity checks and payload bytes end to end. Keep
  counters for accepted/delivered packets, backpressure and errors.
- Confirm no publication before the complete wrapped record and no reuse
  before the consumer owns a complete local copy.

**Exit / milestone C — the minimum useful deliverable:** applications on
both machines can exchange bounded packets via read/write/poll without
cached shared DDR, networking or transport IRQs. Under a healthy session
there are no unexplained corruptions, losses, duplications or deadlocks.
Queue pressure is explicit backpressure, not overwrite.

## 8. Qualify restart behavior and correct the clock

**Work**

- First measure guest raw timer ticks against host monotonic elapsed time,
  using diagnostic packets if useful. Do not guess the corrected frequency
  from a nominal PLL label.
- Update the common DT and its regression expectations from the measured
  result, then boot/validate that actual DT under the approved procedure.
  Do this before interpreting guest timeout durations in the following
  restart tests or relying on TCP timing.
- Test client exit/reopen, interrupted transfer, paused peer, stale session
  rejection and coordinated channel shutdown/reinitialization.
- Test approved guest restarts and driver teardown separately from a whole
  card reset. Stop/drain first; do not use a reset as a substitute for
  proving ordinary teardown. Unresponsive peers should fail closed.
  Cover DM STOP/START/WAKE, guest reboot, firmware/card reset and host PCI
  error/reset/removal. Existing `Maxion_Start()` stops cores without a
  packet handshake; that behavior must join the new lifecycle.
- Verify that a restarted client cannot acquire a second writer or reset
  the other side's live indexes. Count packets lost in deliberate resets;
  do not promise exactly-once delivery across a crash.
- Do not infer safe DDR restaging from successful STOP alone:
  `Maxion_Stop()` currently discards the eviction helper's failure.
  Preserve the documented host-staged recovery path and explicit failure
  handling, not the known problematic warm flash-reload recipe.

**Exit:** repeatable clean restart or explicit link-down, with no old-session
delivery/active-page clearing, plus a validated timer configuration.

## 9. Add point-to-point IP using TUN

**Work**

- Add a small userspace packet-to-TUN bridge on each endpoint. Use
  `IFF_TUN | IFF_NO_PI`, no vnet/offload header and no jumbo/GSO/TSO protocol.
- Enable/verify built-in guest network-device and TUN support; install the
  bridge and required utilities in the initramfs.
  Verify `/dev/net/tun`, configuration tools and explicit IPv4 routes on
  both peers; a Kconfig change alone does not provide a configured link.
- Set MTU to 1500 or less, bounded by the negotiated packet maximum.
  Keep queues bounded and preserve receive progress under transmit pressure.
- Use isolated, nonconflicting static IPv4 addresses, preferably a dedicated
  host network namespace. No default-route changes, forwarding/NAT, external
  exposure or SSH-service installation is part of this milestone.
- Validate ping including a full-sized IP packet, UDP echo and bidirectional
  TCP file transfer with host/guest content hashes. Include bridge restart.

**Exit / milestone D:** ordinary IP applications work through the mailbox,
with matching transfer hashes and no unexplained transport errors. The
network bridge is replaceable; it does not own the ring ABI.

## 10. Measure, document and hand back

- Run an agreed bounded mixed-size/bidirectional soak. Record throughput,
  host-clock RTT distribution, CPU use, queue occupancy, idle behavior,
  backpressure and errors; preserve raw data and exact artifact hashes.
- Set performance goals from those measurements, not PCIe link bandwidth.
  Keep integrity checks and conservative ordering until any optimization
  has its own evidence.
- Test/document the selected rollback and return the UART/card to the
  agreed owner/state. Do not assume “restore hello” is the desired handoff.
- Publish a source/artifact manifest, compatibility matrix, build/boot
  recipe, test results, known limitations and explicit go/no-go conclusion.

**Exit / milestone E:** a reproducible, qualified **single-core development
packet/IP link** within the tested bounds.

Four-core operation is a separate qualification because the LR/probe SMP
erratum remains. Native host/guest netdev work followed the v1 measurements
and has its own bounded qualification above. Allocated notification interrupts,
further batching or a separately reserved SCP pool still require new reviews;
none is required for the minimum packet API.

## Suggested commit boundaries

1. ABI/lifecycle specification and portable tests.
2. Opt-in firmware allocation, initialization and discovery.
3. Host packet endpoint and tests.
4. Guest built-in endpoint, DT/build integration and tests.
5. Raw-packet diagnostic tools, guarded runbook and qualification evidence.
6. Independently evidenced timer correction and regression expectations.
7. TUN bridge, isolated network recipe and integration results.
8. Bounded performance/soak report and handoff documentation.

Keep source implementation and measured claims distinguishable: compiling
a driver or passing a model test does not justify a silicon-success claim.
Primary API references for later implementation are the pinned Linux
`Documentation/driver-api/device-io.rst` and
`Documentation/networking/tuntap.rst`; the preceding research document
contains the repository/manual/RTL evidence locators.

Additional sequencing references on the Maxion bring-up baseline:
ServiceProcessorBL2 `common/main.c:252-262,394,473-474`,
`driver/pcie_configuration.c:175-214,229-270,346-421` and
`driver/maxion_configuration.c:328-343,385-405,559-577`.
