# UART-free Maxion Linux and SSH

**October 11, 2026: design/source review, not implemented or deployed.**
Target: aifoundry1 card 0. The existing user authorization remains in force.
This review performed no SSH, UART, device access or other hardware operation.

**October 12 follow-up:** the user selected esperanto-soc5 for hardware testing.
The [readiness checks](MailboxPacketSoc5HeadlessReadiness.md) passed existing
management access with the old packet session fenced, but discovered that a
separate task had replaced Linux with 9front. No headless implementation was
deployed, and the running 9front RAM session was left untouched.

## Corrected requirement

**No SP UART0 or Maxion UART1 connection or serial interaction is required by
the intended workflow:** provisioning, first Linux boot, SSH, boot confirmation
and orderly shutdown must all be host-controlled.

The earlier [preparation](MailboxPacketAifoundry1Card0Preparation.md) treated the
current UART-based procedure as a requirement. Those dependencies are
**replaceable software choices**, not inherent requirements of Linux or SSH.
Change the firmware/initramfs/control workflow rather than require UART wiring.
Optional serial diagnostic output need not be connected. If the profile must
also suppress every UART peripheral access, cover SP logging, boot stub,
OpenSBI and kernel consoles explicitly.

**The currently staged image is not headless.** Copying Dropbear into it alone
cannot remove its early UART ARM handshake or provide a shutdown completion
receipt after networking has stopped.

## Intended host-side flow

1. Acquire and retain exclusive card-0 ownership; verify target/BDF and firmware.
2. Request one deliberate packet-enabled boot over PCIe management and perform
   the reviewed reset/reinitialization.
3. Discover a fresh packet generation; generate private bootstrap inputs,
   stage OpenSBI/Linux/private initramfs, and start Linux over PCIe.
4. Configure the isolated host network and wait for authenticated SSH readiness
   using a server key pinned before boot.
5. On explicit stop, verify a packet-independent guest fence-completion receipt,
   fence the host endpoint, then perform approved STOP/recovery.

No serial-shell PID1, console typing, UART key retrieval or manual guest network
setup. No automatic rearming after failure. Use explicit host/BDF/paths, never
soc5-hardcoded wrapper defaults.

## A. Replace SP-UART arming, preserve default-off recovery

The existing `Maxion_Packet_Request_Arm()` runs before the management command
handler and normal inbound translations. `Maxion_Packet_Reserve()` writes
diagnostic patterns into candidate iATU4 while **legacy iATUs 0–3 are disabled**.
That prevents an unexpected alias from corrupting a live management/DRAM map.
Calling it from a late management handler fails this precondition; deleting
the check is not a safe headless implementation.

**Leading design: a crash-safe, single-use next-boot request.** A separately
versioned management service, while packet support is OFF, accepts an explicit
prepare/commit from the trusted host with a fresh CSPRNG initialization ID.
Bind it to target, firmware/layout policy and intended attempt; provide
cancellation and unambiguous status.

Early boot, after established SPI/flash services but before candidate MMIO:

1. Validate the eligible request.
2. Irreversibly consume it; wait for storage completion and fresh-read
   verification.
3. Only then expose the one-boot grant in RAM and run the existing cold
   reservation, full-page parity initialization, mapping and publication.
4. Every later failure leaves the request spent; the next boot defaults OFF.

This preserves the packet v1 wire/core and cold ordering. It is **not** a
persistent enable flag, baked/reusable nonce or clear-after-success scheme.

**Durable storage is unresolved engineering, not an existing facility.** The
leading candidate is a separately allocated, canonical physical append-only
ledger, shared across boot-bank selection, with no erase/reuse initially.
Torn writes, ambiguity, invalid bounds or exhaustion must fail closed. Actual
flash power-failure/durability qualification remains necessary.

Do not borrow config/PMIC data, executable padding, counters or apparently unused
offsets. Compatible banks and supported OTA paths must preserve the same ledger,
never restore tickets from an image or copy bank-local grants on fallback.
Legacy updater/raw restore/downgrade behavior must be explicitly constrained.
There is no anti-replay claim against unrestricted restoration of old flash
snapshots. Migration, mask-ROM/layout compatibility and rollback require review.
Boot counters and unproven reset-retained RAM are not substitutes.

A fully fenced late-activation transaction remains an alternative, but requires
host/firmware drain and a control handshake across loss of management mappings.
It is more invasive than replacing only the early activation policy.

## B. Host-controlled Linux boot and discovery

`DM_CMD_MAXION_CTL` already implements STATUS/STOP/START/WAKE, so image staging
and starting Linux do not inherently require UART. START success is not Linux
or SSH readiness.

The host packet endpoint attaches at PCI probe. Ordinary management reopening
or reset reinitialization is not a complete capability refresh: old packet
objects/references and alias reservations can remain. Implement a privileged
per-device refresh/lifecycle operation serialized with reset/AER/remove and
legacy initialization. Reuse validated discovery/mapping; distinguish first
attachment from a truly new boot generation; keep old fds terminal rather than
redirecting them. Preserve alias, readiness, RNG and strict-UC checks.

Use a verified nonempty `mx_packet_bdf` for card 0. This does not isolate common
module replacement from card 1 or eliminate CI/other-user coordination.
Keep one Linux CPU, reviewed memory layout, independent timer checks and
exclusive ownership covering Linux, OpenSBI, relocated DT and OTA scratch.
The existing bootstrap producer must obtain a fresh pristine OFFER and generate
a new private seed; transfer exclusive fd ownership to a persistent controller
explicitly, accounting for the producer's own exclusive open.

## C. Autonomous, private SSH initramfs

Add a separate opt-in profile, leaving the existing development image unchanged.

- A real PID1 supervisor mounts filesystems, reaps children, validates CPU,
  native mode and session identity, retains the guest control fd and configures
  the isolated point-to-point network. No serial shell/getty or unauthenticated
  emergency-console fallback.
- Start the qualified static Dropbear with key-only authentication, unusable
  root password, normal permission checks and forwarding disabled. SSH children
  must not inherit the packet-control fd.
- Generate new per-session server and client keys on the trusted host. Package
  the server key and client public key in a **private** initramfs; retain the
  client private key on the host. Test compatibility with the pinned key format.
- Derive/pin the server public key **before boot**, with strict checking and a
  dedicated launch alias/configuration. No UART fingerprint read, TOFU,
  `accept-new`, unauthenticated key scan or soc5 credential reuse.
- Treat the archive/DT/intermediates as secrets: private directories/modes,
  checked allowlisted inputs, no public HTTP/logs/core dumps or byte-dump errors,
  bounded staging/readback and one-use cleanup. Unlink is not secure erasure.

The host already supplies the kernel, initramfs and entropy; host-provisioned
keys introduce no new trusted party. Authenticated SSH and matching launch/
packet identities establish readiness, not a boot-stub marker alone.

## D. Shutdown must remain verifiable after SSH disappears

The supervisor accepts root-only local requests and issues QUIESCE through its
retained fd. SSH may acknowledge acceptance, but its disconnect, peer QUIESCING,
daemon exit or interface-down do not prove the ioctl finished: networking is
being stopped by that very operation.

Add a separately versioned, freshness-bound completion receipt via the existing
**Maxion→SP boot-status SRAM/management status path**, independent of the packet
page. Review reserved-word ownership, all existing writers, parity
initialization, mapping attributes and API compatibility. Do not commandeer
packet-v1 reserved words or assume cached DDR is coherent.

Publish only after actual guest worker/pump fencing completes, with ordered
word accesses and a coherent snapshot protocol bound to launch/session/request.
The host validates that management-side receipt and completes its own retained-fd
QUIESCE before STOP. Ambiguity is a recovery condition, never inferred success
from absent traffic.

## E. Recovery is separate from UART access

First boot and normal operation should require **no serial connection**.
A failure that also kills firmware/PCIe management still needs an independent
reset/power-cycle/rollback route. That can be non-UART. SSH cannot recover a host
or PCIe path that no longer responds. Verify that route separately rather than
making UART access a proxy for recovery.

## Implementation/qualification order

1. Finalize storage/update/reset contract and versioned control/receipt formats.
2. Implement default-OFF ticket operations and crash-point tests: interrupted
   consume, duplicate/replay, bank switch, OTA/downgrade, exhaustion and zero
   candidate access without a durably consumed grant.
3. Implement host refresh and independent guest receipts; test old-fd lifetime
   and both-card isolation.
4. Build/test PID1, private key/archive provisioning, authenticated readiness,
   failure handling and orderly stop without serial dependencies.
5. Cross-build/review target firmware and migration/rollback, preserving PMIC/
   board data, before any write.
6. Qualify default-OFF boot, one-use activation, SSH and shutdown on card 0
   **with both UART connections absent**, using independent recovery.

This review did not implement these components. The earlier staged artifacts
and running cards were unchanged; no headless ticket, firmware or private SSH
archive was deployed.

## Source basis

- [Boot sequence](../../src/ServiceProcessorBL2/common/main.c),
  [UART arm](../../src/ServiceProcessorBL2/driver/maxion_packet_arm.c),
  [cold reservation](../../src/ServiceProcessorBL2/driver/maxion_packet_iatu.c).
- [Initializer/publication](../../src/ServiceProcessorBL2/driver/maxion_packet.c),
  [management service](../../src/ServiceProcessorBL2/services/maxion_service.c),
  [Maxion boot/status](../../src/ServiceProcessorBL2/driver/maxion_configuration.c).
- [Flash/update implementation](../../src/ServiceProcessorBL2/driver/flashfs.c),
  [guest init](../../src/Maxion/linux/init),
  [guest/bootstrap contract](../../src/Maxion/linux/PacketDriver.md).

Detailed offline reviews, including alternatives and limitations:
`/var/lib/shelley/work/mx-packet/headless-firmware-design.md`,
`headless-guest-design.md`, and `headless-ticket-design.md`.
These are source reviews, not hardware observations or implementation receipts.
