# More aggressive Maxion transport performance work

**October 10, 2026 — original proposal.** It was not an implementation or
hardware qualification; see the subsequent candidate-1 status below.
Follow-up to [measured v1 performance](MailboxPacketPerformance.md).
Only source inspection, an offline operation census and documentation were
performed for this proposal. No hardware was accessed and no production code
or qualified artifact changed. The previous hardware handoff remains the last
observed state, not a newly verified live state.

Subsequent work implements candidate 1 as an
[opt-in native-netdev prototype](MailboxPacketNativeNetdev.md), with offline
tests/builds followed by [bounded native hardware qualification](MailboxPacketNativeNetdevQualification.md).
That report, not this original proposal, records measured performance and
idle-CPU cost. The other candidates below remain separate/unimplemented.

## Why another CRC or sleep change is not the main opportunity

The qualified v1 transport has two 1792-byte SRAM rings, each admitting only
one 1532-byte full-MTU record at a time. Its portable core repeatedly checks
the complete metadata envelope, including reserved words, and copies record
data through aligned scalar 32-bit accesses. See
[`core.h`](../../../et-common-libs/include/transports/mxpacket/core.h) and the
[wire/lifecycle contract](../../../et-common-libs/include/transports/mxpacket/protocol.md).

An offline census used the actual core and existing adversarial test backend:
real model handshake, initialized independent CRC oracle, one unidirectional
1500-byte packet, initially empty rings, and exact receiver-byte comparison.

| Core operation | `read32` callbacks | `write32` callbacks | Order callbacks | Drain callbacks |
|---|---:|---:|---:|---:|
| Host idle service | 237 | 0 | 8 | 0 |
| Guest idle service | 238 | 0 | 8 | 0 |
| Host send1500 | 474 | 384 | 16 | 2 |
| Guest receive1500 | 883 | 1 | 17 | 1 |
| Guest send1500 | 476 | 384 | 16 | 2 |
| Host receive1500 | 881 | 1 | 17 | 1 |

These are **software callback counts, not measured PCIe transactions or
latencies**. They exclude frontend poll/read/revalidation, other worker passes,
and the additional same-page reads inside real drain callbacks. The model drain
does not issue that real read. Native and ASan/UBSan census outputs matched.
Source/artifacts: `/var/lib/shelley/work/mx-packet/next-perf.4BkS21/`;
core SHA256 remains
`bee03ef03b71ef0b01448a73f0abda2212ec85a8423667106b19a48815ec0bdc`.

Of the host's 881 receive reads, 383 copy the complete record; the remaining
498 are validation/header work. Each successful metadata scan reads 105 words,
including 85 reserved words. Two scans per service and two services per
send/receive account for 340 reserved-word reads per core packet operation.
This is an explicit v1 fault-detection contract, **not permission to delete
those checks**.

The working hypothesis is that control-read amplification, scalar data I/O
and shallow buffering constrain the result more than CRC arithmetic. Operation
counts and the weak CRC-only hardware improvement support investigating that
hypothesis; they do not establish the time attributable to each component.

## Ranked experiments

### 1. Kernel-owned packet pump and native point-to-point netdev

Replace both TUN/userspace bridges with a network interface integrated into
the existing host PCI driver and guest platform driver. Give one kernel
transport context responsibility for queue progress, rather than repeatedly
entering the transport through userspace poll/read/write.

Start with the unchanged v1 core and access contract. Use bounded packet/time
budgets, active/idle scheduling and queue stop/wake backpressure. On the one
qualified guest CPU, an unconditional polling thread would compete with TCP
and applications; no permanent busy-spin or SMP assumption.

A dedicated process-context pump can retain existing mutex-based I/O
serialization and feed a bounded network receive queue. Do not move the
current sleeping/mutex path directly into softirq NAPI or `ndo_start_xmit`.
Raw character ownership and netdev ownership must be mutually exclusive;
the raw API's EFAULT/reopen guarantees and control-plane shutdown remain.
NAPI is an integration option after execution-context/lifetime review, not a
drop-in replacement that automatically makes this transport fast.

**Question answered:** how much of the gap is frontend validation, scheduling
and bridge overhead? This is the first substantial software prototype I would
try, without needing a different memory target.

### 2. Negotiated v2 with a compact, fully validated control path

Design control around the fields required to prove current ownership,
generation, state and valid credits. Aim for tens, rather than hundreds, of
control reads per transaction. Remove redundant software entry paths and
unnecessarily large control structures, not packet integrity.

Keep per-record CRC, full session association, sequence/bounds checks,
single-writer ownership, stable snapshots, publication ordering and revocation
checks across data movement. A local mutex cannot prevent a peer or firmware
transition: cached observations must not silently span an unlocked user copy
or substitute for a required commit-time generation check.

This requires a new ABI, negotiation, independent model and explicit corruption
coverage. Moving static validation to attach or a periodic scrub alone changes
v1's detection latency; it is **not** an equivalent fast implementation.
Instead investigate a smaller fully validated layout. Any deliberate change
to fault semantics must be stated and approved, not hidden behind a fast flag.
Keep v1 as a supported fallback and reject mixed/unsupported configurations.

**Question answered:** how much useful throughput can the same SRAM deliver
once control traffic is structurally reduced?

### 3. Mailbox control, deeper uncached SCP payload queues

Keep bootstrap/control in PC-MX but reserve a Minion scratchpad payload pool.
An illustrative starting target is 64 KiB per direction, with 32 two-KiB slots,
instead of one full-MTU record per direction. This is an allocation target,
**not a claim that this pool is currently available or mapped**.

Use bounded slot indexes and lengths, not peer-supplied physical pointers.
Pipeline packet production, copying and credit return. Batch publications and
notifications where the new ownership protocol proves them safe, with latency
bounds and per-packet validation.

The [coherency audit](CacheCoherencyFeasibility.md) identifies enabled Minion
SCP as a candidate, not ordinary PU SRAM or an allegedly uncached DDR alias.
Before access, establish actual enabled capacity, allocator exclusion, SP
permissions, accessible routes, mapping/iATU capacity, allowed widths and
cross-target completion. A mailbox readback is not automatically proof that
earlier stores to a different SCP target reached it.

**Question answered:** how much is lost to one-record credit turnaround?
Depth alone does not eliminate scalar PIO costs or promise a 32x gain.

### 4. DMA bulk payloads between reserved SCP and host DMA buffers

This is the highest-ceiling candidate: move whole buffers or batches using a
reserved DMA engine/queue, instead of CPU-issued word reads for payloads.
The mailbox remains the control/bootstrap path; payload ownership moves only
after validated completion and full integrity/session checks.

Host DMA-API buffers address host CPU/device visibility. They do **not** make
cached Maxion DDR coherent. Initially retain genuinely uncached device-side
bounce storage, unless a separate complete cache-maintenance contract has
been proven.

Audit the specific engine's SCP and host-memory routes, address/alignment
restrictions, completion semantics, allocation ownership and isolation. An
existing SDK DMA command is not proof of this route, nor permission to run
SDK workloads alongside Linux. Stop must prevent submissions, stop/drain
in-flight DMA and only then revoke/free either side's storage. Test late
completion, failed descriptors and reset/removal explicitly.

**Question answered:** can removing per-word host payload reads provide an
order-of-magnitude-class improvement? That is a research goal, not a measured
speedup or a promise of any particular PCIe utilization.

### 5. Coalescing, larger transfers and qualified bulk PIO

After deeper storage exists, amortize descriptor/publication costs over
multiple packets, with bounded batching latency. Keep per-packet CRC/session
verification; TCP checksums are not a replacement. Larger transport batches
need not require a larger external IP MTU. GSO/GRO or jumbo MTU support is a
later, separately negotiated network/transport change; it cannot fit into
today's one-record ring merely by changing a command-line MTU.

If DMA is unavailable, investigate wider/burst payload access only on a target
whose exact access contract supports it. WC, `readq`, `memcpy_fromio` or raw/
relaxed accessors are not safe generic substitutions for v1's qualified
32-bit operations. Separate payload and control mappings appropriately; do
not create incompatible aliases. Wider CPU accesses might still be split
internally and must be measured, not assumed faster.

## Suggested execution and decision gates

1. Preserve qualified v1. Add narrowly scoped CPU/I/O/wait instrumentation in
   a future approved hardware session; measure real frontend and core costs.
2. Prototype the bounded kernel pump/netdev on unchanged v1. Compare raw
   transport and IP separately to identify whether the bottleneck moved.
3. Model compact v2 while auditing SCP allocation and DMA routing offline.
   Stop a candidate whose required route/reservation cannot be established.
4. Qualify deeper SCP queues first, then DMA over those queues, retaining a
   CPU-copy reference implementation to isolate causes of regressions.
5. Compare fixed-size and long streams, both one-way directions and duplex,
   with declared time bounds, multiple trials, CPU cost and latency tails.
   Retain all failed/regressed trials and rerun integrity, backpressure,
   generation/revocation, fencing and SDK-compatible handoff gates.

Real notification support is optional subsequent work: allocate an actual
route/vector and prove arm/recheck/lost-wakeup behavior. Do not steal existing
management IRQs. Notifications reduce wasted polling but do not themselves
remove the per-packet data-transfer cost.

The likely large gain requires **fewer control transactions + deeper queues +
bulk transfer**, rather than another CRC implementation. Native netdev is the
first practical prototype; SCP plus DMA is the larger architectural bet.
No numerical end-to-end speedup is claimed before measurement.

## Public API references

Linux 6.12 documentation consulted for generic API constraints, not as evidence
that this card implements a particular DMA/coherency/IRQ path:

- Device I/O: `https://www.kernel.org/doc/html/v6.12/driver-api/device-io.html`
- DMA mapping: `https://www.kernel.org/doc/html/v6.12/core-api/dma-api-howto.html`
- NAPI: `https://www.kernel.org/doc/html/v6.12/networking/napi.html`

Actual host 5.15 and guest 6.12 API/configuration support must be checked for
any chosen implementation; newer kernel examples are not automatically usable.
