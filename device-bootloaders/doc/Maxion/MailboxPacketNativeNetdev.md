# Native Maxion/host IP interfaces

**October 10, 2026: initially implemented and tested offline.** The subsequent
[hardware run](MailboxPacketNativeNetdevQualification.md) now supplies bounded
single-board, single-CPU IPv4 qualification, 144 MiB of verified TCP traffic,
measured goodput/idle CPU cost and a default-off/stopped handoff. This design
document's offline evidence below remains historical, not a replacement for
that report's exact artifacts, limits and current deployment snapshot.

The later [user-session handoff](MailboxPacketNativeUserSession.md) records a
fresh native link intentionally left running for interactive ping, with its
own timestamp, console access and retained-control shutdown instructions.

This implements candidate 1 of the
[next-performance proposal](MailboxPacketPerformanceNext.md): a native Linux
network interface at each endpoint, with no userspace TUN bridge. It does not
implement that proposal's v2 protocol, deeper storage, DMA or new interrupts.
The previous [raw/TUN hardware results](MailboxPacketPerformance.md) remain
historical results for their recorded sources/artifacts, not qualification of
these new binaries or native mode.

## Scope and activation

| Endpoint | Explicit opt-in | Interface name template |
|---|---|---|
| Existing host PCI driver | `mx_packet=1 mx_packet_netdev=1` | `etmx%d` |
| Built-in guest driver | boot argument `et_mx_packet.netdev=1` | `mxp%d` |

Both switches default off. Host `mx_packet=1` alone retains the raw API.
Normal firmware discovery and trusted guest bootstrap remain mandatory;
native mode never enables an uninitialized page, changes the PCI binding,
adds a PCI function, or bypasses an alias/resource/entropy check. No interface
is created by an ordinary unarmed boot. In an explicitly enabled binding the
interface is registered administratively down, with no addresses or routes.
The kernel still attaches/services its transport in that state.

The helper uses Linux `struct net_device`, `ARPHRD_NONE`, point-to-point,
NOARP and multicast flags: **raw IP, not Ethernet frames**. It has no MAC
address or hardware port. MTU defaults to 1500, with permitted range 68–1500.
The helper recognizes IPv4 and IPv6 envelopes, but the preserved guest kernel
configuration has **CONFIG_IPV6=n**. This build is therefore IPv4-only at the
guest network stack; IPv6 operation requires a separate configuration/build
and qualification, not merely assigning an address.

For an already-authorized, freshly bootstrapped deployment, the corresponding
configuration would be ordinary Linux networking, for example:

```sh
# Host (inside the approved isolated test namespace):
ip addr add 192.0.2.1 peer 192.0.2.2 dev etmx0
ip link set etmx0 up

# Guest:
ip addr add 192.0.2.2 peer 192.0.2.1 dev mxp0
ip link set mxp0 up
```

These are illustrative interface commands, **not** a reset, loading or
bootstrap recipe. Do not change primary host routes or start SDK allocation
alongside Linux. Existing exclusive ownership, one-CPU, bootstrap, coordinated
shutdown and recovery gates still apply. See the
[host instructions](../../../et-driver/README.md) and
[guest integration](../../src/Maxion/linux/PacketDriver.md).

## Packet processing and scheduling

The shared Linux-only
[`netdev.h`](../../../et-common-libs/include/transports/mxpacket/netdev.h)
is exported verbatim for host packaging and the guest kernel overlay.
The existing portable core, wire layout, CRC/session/sequence checks,
32-bit MMIO accessors, barriers and drain/readback operations are unchanged.
No cached-DDR sharing, DMA, wider accesses, new MSI/PLIC route or SMP assumption
is introduced.

- `ndo_start_xmit` only transfers SKB ownership into a bounded, 32-entry
  software queue. It performs no MMIO, user copy or mutex operation. A full
  queue returns BUSY without modifying, retaining or freeing that SKB.
- One process-context kernel thread uses the existing frontend I/O mutex for
  attach, service and the real core send/receive operations. The old raw
  delayed worker does not run in native mode.
- RX and TX each get an attempt per processing pair. A pass is capped at
  four pairs/eight record attempts and a 500-microsecond elapsed-time target,
  checked between pairs. That target cannot interrupt one core operation or
  softirq execution: it is **not a worst-case execution-time guarantee**.
- Every pass calls `cond_resched()`, including continuous enqueue/kick storms.
  Timed waits use high-resolution sleeping, not a permanent polling spin.
  A full peer ring is not itself a reason to bypass sleep.
- The read-only host `mx_packet_poll_us` and guest `et_mx_packet.poll_us`
  parameters accept 50–10000 microseconds, default 250, in native mode.
  Administrative-down polling waits at least 2000 microseconds. Actual
  cadence includes work duration and scheduler delay; neither timer precision
  nor optimum performance on silicon is claimed.
- The queue head remains owned/queued across insufficient credits; a later
  credit observation wakes transmission without needing a new packet.
  Pending driver-owned SKBs expire after five seconds when the pump next
  runs. This excludes socket/qdisc backlog and already-published SRAM data;
  it is not a hard real-time lifetime bound or proof of remote liveness.
- RX storage is allocated before the core copies a packet directly into it.
  Allocation failure or administrative down consumes/validates the record
  into discard storage and records a drop, without delivering it to Linux.

No driver/hardware scatter-gather, checksum or segmentation offload is
advertised. Linux may add its generic software GSO/GRO feature bits during
registration; those are not hardware offloads or permission to submit a
transport-oversize GSO frame. A defensive checksum fallback uses the kernel's
Internet/SCTP-aware helper. Netpoll/netconsole are explicitly disabled because
the queue locking is BH-safe, not hard-IRQ-reentrant.

## Ownership, shutdown and statistics

Mode is fixed for a binding/boot. In native mode the original root-only,
exclusive control fd still supports GET_INFO and QUIESCE, but its read/write
operations return `EBUSY` while healthy. Cached terminal errors take precedence.
Control poll reports terminal events only; denied raw I/O and poll do not
perform MMIO or prefetch packets. Host GET_INFO retains its explicit diagnostic
refresh; guest GET_INFO remains a cached snapshot plus raw time sample.
Neither endpoint advertises raw read/write readiness in native mode.

`ip link set ... down` is **not QUIESCE**: it prevents new network submissions,
purges pending software TX, and leaves the same transport session/sequence
space running. Incoming records are validated and dropped while down.
Up does not reset the mailbox; fresh successful service restores carrier/TX.
V1 still cannot detect an unchanged mailbox whose remote CPU silently halted.

QUIESCE is the existing permanent local transport fence. Frontend stop is
latched under the I/O mutex; a healthy owned generation is quiesced, while
already-faulted frontends perform no further core/MMIO calls. Outside that
mutex, stop joins the native thread and discards pending software packets
before unmapping. AER/removal never initiates quiesce writes on the host.
Unregister/free and repeated control-fd QUIESCE are serialized with the
frontend stop mutex; open control fds can survive device removal safely.
Terminal interfaces cannot be rearmed by link down/up.

The fence prevents **new** helper submissions after return. SKBs already
accepted into Linux's asynchronous backlog are not withdrawn, and sockets
may observe them later. Fencing is neither a delivery acknowledgment nor
proof that the other endpoint stopped. Both endpoints must still be quiesced
before the approved Maxion stop/reset procedure.

`ip -s link` counters describe native enqueue/stack-submission and local
drops. TX packet counts mean core enqueue, not peer delivery. Linux accounts
for its own backlog rejection; the helper does not double-count it. GET_INFO
retains the original transport counters and fault diagnostics, including
records received and intentionally dropped while the netdev was down.

## Initial offline evidence and deployment gates

Artifacts/logs live under
`/var/lib/shelley/work/mx-packet/native-netdev/`. Saved qualified source/build
trees, firmware, deployed module, registered DKMS sources, DT/bootstrap
artifacts and hardware were not modified. A local GCC12 build dependency was
installed for the existing Linux 6.8 headers; no test module was loaded.

Reproducible source-level checks:

```sh
# From repository root, with new output directories:
et-common-libs/tests/mxpacket/test-netdev.sh
et-driver/tests/test-packet-host.sh /path/to/new-host-test-output
device-bootloaders/src/Maxion/linux/test-packet-frontend.sh /path/to/new-guest-test-output
python3 -B device-bootloaders/src/Maxion/linux/test-packet-overlay.py
```

The shared-helper suite compiles the actual helper and unchanged core in
optimized and ASan/UBSan builds, plus CONFIG_NET=n fallback. Its 31 fixture
groups cover IP envelopes, malformed data, queues/credits, RX despite full TX,
expiry, down/up, stats, constructor cleanup, actual core CRC/generation/
identity faults and controlled cuts in the actual thread function. The
separate host/guest frontend suites retain raw API regression coverage and
exercise native control/lifecycle integration with the helper API stubbed.
They include no-after-fault/stop MMIO and surviving-fd teardown tests.

Final source-level reruns: **31 shared-helper fixture groups**, **2722 host
frontend checks**, the complete guest raw/native suite, and both actual-overlay
installer tests passed. The unchanged core's complete native and ASan/UBSan
suites also passed: 1,344,000 wrap/length/direction cases, 5018 handshake
schedules, 60,000 randomized FIFO operations and 40,000 concurrent frames per
respective suite, plus its independent CRC tests. See `final-shared.log`,
`final-host-tests.log`, `final-guest-tests.log`, `final-overlay-tests.log` and
`core-regression.log` (exit 0).

Build checks cover a complete host module and standalone header packaging
against local Linux 6.8.0-138 headers, and the actual guest/helper plus full
Linux 6.12.112 RISC-V Image in **new** source/output trees. Guest CONFIG_NET=y/n
driver builds also check the unsupported-networking fallback. Upstream
5.15.140 source was checked for the specific checksum, netpoll and RX-drop
APIs, but the production host's **5.15.140-release-94a7f6a-81353a4** headers
were not available locally: the 6.8 module is not its deployment artifact.
The final host builds emitted nonfatal stack-frame warnings in unchanged
legacy event/PCIe files, not the packet frontend/helper. Guest W=1 builds
reported no warnings. Source/header byte comparisons against both build
copies passed.

| Prototype artifact (not deployed) | SHA-256 |
|---|---|
| Unchanged portable core | `bee03ef03b71ef0b01448a73f0abda2212ec85a8423667106b19a48815ec0bdc` |
| Shared native helper | `e65a019ef038614b938855ee2898d82aff948e7d2b4ed0ed86f16e9fcd16e455` |
| Host module, local Linux 6.8 headers | `c857231266ffc000c04ccb98c40dd7fb088d33782a72165c47a0613222b6e4ec` |
| Guest Linux 6.12.112 Image | `27324b91794be92c3b2b43ad1189ec341798cebd8b74b9e463e7624e2b1cabb1` |

Independent review found and the implementation corrected netpoll IRQ-lock
recursion exposure, duplicate Linux-core RX-drop accounting, and guest
teardown MMIO after a frontend-only fault. Regression coverage was added;
final review reported no remaining blockers in the inspected scope.

These tests are not runtime Linux TCP/IP tests. Mock locks/scheduling do not
prove concurrent Linux waitqueue, RTNL, BH or kthread-join behavior; mock
SKBs do not prove kernel allocator/checksum mathematics. Kernel compilation
does not establish runtime locking, real posted-write completion, performance
or hardware safety. The guest's optional comparison to an older October 6
initramfs found a preexisting init-text mismatch; that failed comparison is
retained, while the current unchanged-builder/default-content tests pass.

The subsequent hardware report records completion for its one-board scope.
For another deployment/performance claim: build for the exact host kernel, review
the combined source, then separately authorize isolated one-CPU hardware
qualification. Check actual interface/control ownership, ping/UDP/TCP,
backpressure, CPU use and latency, long one-way/duplex integrity, administrative
down/up, quiesce/removal/fault races and SDK-compatible unarmed handoff.
Compare against the preserved raw/TUN baseline with the same goodput definitions.
