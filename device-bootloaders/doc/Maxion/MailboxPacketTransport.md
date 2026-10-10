# A mailbox-only packet link for Maxion Linux

Date: **2026-10-09**. **Exploration/design only: no implementation, build,
hardware access or live test.**

This follows the [phase-1 coherency audit](CacheCoherencyFeasibility.md).
Here “guest” means Linux running on physical Maxion cores, not a VM.

For the staged work, acceptance criteria and hardware-approval boundary, see
the [implementation plan](MailboxPacketImplementationPlan.md).

## Recommendation

**Start with the dedicated 4-KiB PC-MX mailbox alone, containing two
single-producer/single-consumer byte rings.** Put complete packet records
inside those rings. Do not make packet descriptors point into cached DDR.
SCP payload storage is an optimization for later, not a prerequisite for
a functional packet interface.

The source evidence now supports this more strongly than a hypothetical
uncached carveout:

- `0x30001000..0x30001fff` is **4096 bytes of actual shared SRAM**, not a
  hardware FIFO or a set of read-to-clear registers.
- Host PCIe and Maxion accesses converge on the same backing storage.
  Maxion takes its CPU-uncached MMIO path, bypassing private cache, local
  L2 and DDR/L3. No Maxion custom cache-flush operation is required.
- The PRM permits SP/Maxion/PCIe reads and writes; the inspected source
  route configurations enable the two intended peers. SP access and boot
  initialization mean software ownership still must be established.
- There is already a matching **software design precedent** in this
  repository: the SP's separate 4-KiB mailbox holds 512 bytes of interface
  metadata plus two 1792-byte circular queues. [H1-H3, Q1]

This is a source-supported candidate, **not a tested working link**. Its
remaining gates are finite: ownership/initialization, host exposure, exact
word-access/ordering qualification, reset lifecycle and software integration.

## 1. Reuse the existing queue pattern, not the management queues

The common-library VQ wraps a circular byte buffer. Host-side
`et_circbuffer_push/pop` already demonstrate:

- one producer-owned head and one consumer-owned tail;
- variable-length records;
- wrap handled as two copy spans;
- checking capacity before writing;
- publishing an updated index after the corresponding data operation.

The existing queue has a **32-byte control block** containing four 64-bit
fields. A `0x700`-byte region therefore contains 1760 data bytes, with one
byte left empty. Even retaining that overhead, a 1500-byte packet plus
a proposed 32-byte packet header, rounded to eight bytes, occupies
1536 bytes and fits. **Network-packet fragmentation is not required just
because the mailbox is small.** [Q1-Q3]

Important boundaries:

- These are the platform's own **VQs, not virtio virtqueues**.
- PC-SP/PC-MM queues remain owned by management/operations. Reusing the
  pattern does not authorize sending packet data through their command
  dispatchers, changing `is_mgmt`, or stealing their IRQs.
- Existing 64-bit publications and mixed-width I/O helpers are not
  automatically the right Maxion access contract. Some host 64-bit helpers
  can fall back to two 32-bit accesses. Firmware memory helpers also have
  SP/Minion-specific behavior.
- Reuse the design and relevant wrap/queue logic only after adaptation;
  do not claim unchanged code or wire-format compatibility. [Q2-Q4]

## 2. Proposed small packet ABI

The following is an **illustrative new Maxion layout**, not an existing ABI
and not a request to initialize the page now. Unlike the legacy VQ layout,
all ring indexes are in the control prefix, so each ring below is entirely
data storage.

| PC-MX-relative interval | Bytes | Proposed role |
|---|---:|---|
| `[0x000,0x200)` | 512 | Protocol/version, per-peer session/state, four indexes, capabilities and diagnostics |
| `[0x200,0x900)` | 1792 | Host-produced, guest-consumed packet ring |
| `[0x900,0x1000)` | 1792 | Guest-produced, host-consumed packet ring |

Use naturally aligned **32-bit little-endian I/O publications**, one writer
per index. Separate host-owned and guest-owned control words into distinct
aligned control areas; never rewrite a whole shared control block using a
stale local copy. Do not use peer-visible locks, LR/SC, AMOs or compare-exchange.

For ABI v1, each record would have a fixed **32-byte header** covering byte length,
record length, sequence/session identification, type/flags and optional
integrity checking. Payload follows inline; initialize padding to a
four-byte boundary. The complete record length is
`round_up(32 + payload_length, 4)`, including padding.
Reserve four bytes of each ring to distinguish full
from empty while keeping offsets word-aligned.

Capacity arithmetic for this proposed layout:

- data ring: 1792 bytes;
- maximum occupied space with the four-byte gap: **1788 bytes**;
- 1500-byte IP packet plus a 32-byte header: **1532 bytes**, already
  four-byte aligned;
- enough for one full-MTU packet in each direction simultaneously, with
  a small amount of residual space, or several smaller packets.

Store **bounded byte offsets modulo 1792**, not free-running 32-bit byte
counters indexed by a power-of-two mask. 1792 is not a power of two, and
counter overflow must not change the physical wrap position. A sequence
number can be separate from the ring offset.

Both offsets must be below 1792 and multiples of four. For validated
offsets, occupied bytes are `(head + 1792 - tail) modulo 1792`, and free
bytes are `1788 - occupied`. Apply these bounds before accessing the ring.

A header or payload may span the end/start of its ring. Copying its two
physical spans is **ring wrap, not packet fragmentation**: reserve room
for the whole record and publish the producer index only once, after both
spans are complete. No padding-marker protocol or packet reassembly scheme
is necessary for that wrap.

Require at least 32 published bytes before reading a record header. Then
validate payload length, the expected aligned record length, session and
availability of the entire record before copying. Never advance the
consumer index from an unchecked peer length. Bound every access to this
page and every destination to its local packet buffer. Do not accept
peer-provided physical pointers. A malformed record is a channel error,
not an opportunity to inspect arbitrary device memory.

## 3. Ownership, ordering and progress

### Producer/consumer contract

1. The producer checks credits and prepares the complete record in its own
   memory, including initialized tail padding.
2. It writes the reserved ring space using the agreed I/O access width.
3. It establishes payload visibility/order, then publishes its head.
4. The consumer observes that publication with the required I/O ordering,
   validates and copies the complete packet into **its own** memory.
5. Only after the copy is complete does it publish its tail, releasing
   space for reuse.

Queue-full means backpressure, not overwrite. Packet send should enqueue
the entire packet or report no room; it must not expose a partial packet.
Both endpoints must continue servicing receive traffic and credits while
their transmit ring is full, rather than deadlock by blocking their only
progress worker on transmission.

### MMIO ordering, not ordinary shared-RAM atomics

The conservative first access envelope is aligned **32-bit scalar I/O**
for both control and payload, with padded final words. Source tracing
preserves contiguous word strobes, and the SRAM preserves untouched bytes
and their parity. The endpoint services a transaction at a time and writes
an aligned word on one SRAM write edge. This supports the proposed width;
it is not an end-to-end silicon atomicity measurement. [H2-H3]

The Maxion I/O MSHR waits for an ordinary uncached response, and the fence
ready path includes that MSHR becoming idle. This is different from the
custom cache-flush completion defect. Still, intermediate bridges and host
posted writes require an explicit completion contract. [H4]

Use I/O-aware accessors and full I/O/memory ordering at handoff boundaries.
The RISC-V `smp_*` barriers only cover ordinary memory domains, whereas
`mb()` covers I/O too. `volatile`, ordinary memcpy, or `smp_store_release`
alone is not the contract for this link. Start with a **non-WC/device host
mapping**, not the staging tool's write-combined behavior. [L1, Q4]

The review baseline should include a safe **same-mailbox readback** for
host posted-write draining before publication, with analogous completion
requirements for guest stores and credit return. SRAM reads have no FIFO
side effects. Exact barriers/readback placement and proof that publication
cannot overtake payload remain qualification gates, not a claim that an
arbitrary read flushes every path. Initial integrity/readback checks can
be stricter than the eventual fast path.

### Startup/reset is part of the protocol

Choose one coordinated initializer for the full page, including valid SRAM
parity, before exposing it as ready. Do not poll uninitialized memory and
assume a zero header. SP BL1 can clear the window, but that loop is
conditional; controller reset does not initialize the data array, and a
Maxion core reset is not a whole-mailbox reset. [H5]

Negotiate version, features, per-peer boot identity and a session generation.
Only activate queues after both peers agree. On peer restart, stop traffic,
quiesce/drain old accesses and renegotiate before resetting indexes. A
generation tag does not itself drain late posted writes. Do not zero the
mailbox while the other peer is active.

### Polling first

A bounded worker on each side can service both rings, with backoff while
idle and a clear link-down/timeout state. One logical producer/consumer per
ring is enough; multiple local clients are serialized in each endpoint's
own memory.

No new interrupt is needed for this first version. All four host MSI vectors
currently have management/operations meanings. Poll-only packet transport
does not mean removing the normal driver/MSI startup required by existing
firmware. Later notifications require their own allocated route and
lost-wakeup/recheck contract. [B3]

## 4. Exposing the mailbox to the host

The ordinary memory/storage path is present, but **the current BAR ABI does
not map PC-MX**.

### Preferred clean control-BAR extension

Current BAR2 is exactly **16 KiB**, with no free tail:

| Current BAR2 interval | Owner |
|---|---|
| `[0x0000,0x1000)` | PC-MM |
| `[0x1000,0x2000)` | PC-SP |
| `[0x2000,0x4000)` | PCIe trigger windows |

An append-only design would add
**BAR2 `[0x4000,0x5000)` -> PC-MX `[0x30001000,0x30002000)`**,
keeping every existing offset intact. The resulting 20-KiB requirement
needs a **32-KiB BAR2 aperture**. Firmware/DIR discovery and host resource
assignment must agree. This requires planned enumeration/resource
reassignment; it is not a live change to the present 16-KiB mapping. [B1]

### Existing-aperture alternative: BAR0's final page

For the audited firmware's supported 4/8/16/32-GiB DDR configurations,
BAR0's final page, **`[0x7fffff000,0x800000000)`**, lies outside its
DRAM translation and advertised host-managed/P2P memory. At 32 GiB, the
DRAM translation ends at offset `0x7fbfff000`, leaving a 64-MiB gap before
that final page. This is **untranslated aperture slack, not a free DDR
allocation**. [B2]

Mapping that page to PC-MX could preserve current BAR sizes. It still
requires an explicit firmware-owned mapping/discovery contract and a
dedicated non-WC host view. The generic host mapping helper otherwise
chooses WC for prefetchable BAR0. SRAM's lack of read side effects makes
this a plausible alternative; no unrelated trigger registers should be
included. Reject the option if the approved firmware's actual bounds or
ownership differ. Do not probe that currently unmapped page.

### Shared gate for both options

Both require a **fifth inbound iATU region**. Current firmware uses regions
0-3. Generated maps describe inbound regions 0-31 and include suitable
4-KiB-granularity registers for region 4, but the actual external PCIe
controller synthesis constants are absent from the supplied tree.
Therefore spare region 4 is a well-supported candidate, **not confirmed
silicon capacity or live ownership**. Neither changing BAR size nor using
the tail manufactures an extra translation. [B1-B2]

Keep firmware as the translation owner and the normal host driver bound.
Its existing userspace mmap allocates host DMA memory; it is not a mailbox
mapping. Root access to sysfs `resourceN` is also not universally permitted
under lockdown/strict-IOMEM policy. A future packet endpoint should expose
only the agreed page through a coordinated owner/API, not take over the
PCI function or relax host protections. BAR4/5 is internal PCIe/MSI-X
storage, not a spare general-purpose mailbox BAR. [B3]

## 5. Packet API and a usable network interface

First expose a packet endpoint with:

- packet-oriented read/write, preserving one-packet boundaries;
- a negotiated maximum packet size, initially **1500 bytes**;
- readable/writable readiness and bounded backpressure;
- link/session status and diagnostics;
- no zero-copy pointers into peer-owned data.

For ordinary networking, bridge that endpoint to **TUN** on the host and
guest. TUN carries IP packets, so the initial link can be a simple static
point-to-point IPv4 connection without Ethernet/ARP emulation. The two
Linux TCP/IP stacks then provide their normal sockets and protocols.
Specify `IFF_TUN | IFF_NO_PI`, without `IFF_VNET_HDR`, so the bridge receives
raw IP packets without a packet-information or offload header. Set each
interface's MTU no higher than the negotiated transport maximum.
Use TAP only if Ethernet frames/bridging are actually required.
No GSO/TSO/jumbo/offload protocol in the first version. [L2]

The intended initial layering is a controlled MMIO/packet-access component
plus a userspace TUN bridge on each side, not unrestricted `/dev/mem`
access and not pretending the mailbox already is a virtio device.
A guest netdev could later replace the guest userspace bridge while
retaining the packet wire protocol.

This **does require future software/configuration work**. The saved Maxion
image has `CONFIG_INET=y`, but network devices and modules are disabled;
TUN is not built and IPv6 is disabled. A new built-in transport/network
configuration and planned boot are needed. A network link also does not
install SSH or any other userspace service. None of that work is performed
by this exploration. [L2]

## 6. Performance scope and growth

The mailbox can hold one full-MTU packet per direction, not a deep burst
queue. Throughput will depend strongly on MMIO access cost, polling,
publication/readback and credit-return latency. This is a candidate for
a **functional packet link**, not a PCIe line-rate claim. Use host monotonic
timing for later measurements and resolve guest timer calibration before
interpreting TCP timeout/latency behavior.

After correctness, keep the same packet API and investigate a larger
reserved Minion SCP pool for queue depth/batching. Moving payload and
control to different targets requires a fresh ordering review. DMA,
interrupt optimization and virtio are separate later decisions.

This removes the transport's need to share cached DDR. It does **not**
reserve the existing Linux/OpenSBI/DTB footprint from SDK/MM allocation,
or fix the independent LR/probe SMP erratum. Existing exclusive-card,
single-UART-owner and later hardware-approval requirements remain.

## 7. Next decision gates — not an execution request

1. Confirm a usable extra inbound translation from authoritative controller
   configuration and agree its owner.
2. Choose BAR2 extension versus the bounded BAR0-tail alternative; agree
   discovery, compatibility and host driver access.
3. Reserve PC-MX and define initialization, parity and reset ownership.
4. Finalize the 32-bit word-access/publication and posted-write-drain contract.
5. Only then review a minimal implementation and separately authorized
   word-integrity, wrap, backpressure, restart and packet tests.

The circular-buffer capacity problem is already answered positively.
The next work is **integration and qualification**, not another attempt
to make ordinary BAR0 DDR coherent by changing mapping flags.

## Evidence and scope

Repository baseline: `fda827bf4a21576ffec38238650b3f32753de536`.
Linux source: `/tmp/mx/repro/linux` (6.12.112); configuration:
`/tmp/mx/repro/linux-build/.config`. Private RTL root/revision and saved
boot evidence are those pinned in the preceding coherency audit.
Only paraphrased wiring/behavior facts and local references are recorded;
no proprietary RTL/attachments are copied here.

- **H1:** `etsoc-hal/include/hwinc/hal_device.h:119-120`;
  `etsoc-hal/include/hwinc/pu_mbox_pc_mx.h:19-25,35-69`;
  PRM section 15.1.3.1/table 15-26 and section 15.8.2/table 15-103.
- **H2:** RTL `mesh/stableNoCpcie/noc_registers.csv:747`;
  `mesh/stableNoCiospu/noc_registers.csv:791,2213`;
  `ioshire/maxshire/maxneigh/maxneigh.v:229-242`;
  `ioshire/maxshire/top/maxshire_sc_bridge.v:98-108,135-141`;
  `shire/uncached/uncacheable_noc.v:310-328,423-465`.
- **H3:** RTL `ioshire/pu/top/orig/pu.v:2524-2575`;
  `ioshire/common/scram/scram_axi.v:16-19,204-271,470-501,743-752,774-832,874-946`;
  `ioshire/maxshire/maxneigh/axi2etl.v:337-366,386-428`;
  `shire/uncached/noc_etlink_to_axi.v:62-106,166-201`.
- **H4:** Generated core
  `ioshire/maxshire/maxneigh/maxion/tile/orig/boom.system.TestHarness.ETSoCConfig.v:112228-112345,114636-114652,115081,123394-123482,159142-159175`;
  RTL `shire/uncached/uncacheable_noc_tosys_handler.v:60-68,95-136`.
  These establish local ordinary-I/O response tracking, not a measured
  complete PCIe ordering guarantee.
- **H5:** `device-bootloaders/src/ServiceProcessorBL1/src/bl1_init_handler.S:18-27,83-104`;
  SRAM reset behavior in H3; archived `SW-17368` and `SW-17396` requests.
  A symbol/address search found no current functional PC-MX transport in
  these snapshots; that is not a formal reservation or proof against
  unprovided/dynamically addressed users.
- **Q1:** `device-bootloaders/src/ServiceProcessorBL2/include/config/mgmt_build_config.h:34-39,49-55,248-283,303-315`.
- **Q2:** `et-common-libs/include/transports/circbuff/circbuff.h:38-45,114-165`;
  `et-common-libs/src/transports/circbuff/circbuff.c:41-55,89-129,167-214`;
  `et-common-libs/src/transports/vq/vq.c:68-69`.
- **Q3:** `et-driver/et_circbuffer.h:26-57`;
  `et-driver/et_circbuffer.c:28-64,83-114`.
- **Q4:** `et-driver/et_io.h:11-24`, `et-driver/et_io.c:20-152`;
  `et-common-libs/include/etsoc/isa/etsoc_memory.h:206-248,265-287`;
  `et-driver/et_vqueue.c:373-388,481-495`.
- **B1:** `device-bootloaders/src/ServiceProcessorBL2/include/config/mgmt_build_config.h:27-31,466-473`;
  `driver/pcie_configuration.c:371-418,554-607,624-715` and
  `config/dir_regs.c:70-77`, relative to ServiceProcessorBL2.
  Region-4 map: `etsoc-hal/include/hwinc/pcie0_dbi_slv.h:3615-3636,101021-101027,101262-101346`;
  missing external controller constants named by RTL `pshire/pcie_ip.f:200-211`.
- **B2:** ServiceProcessorBL2 `driver/mem_controller.c:387-415`;
  `driver/pcie_configuration.c:664-680`;
  `et-common-libs/include/system/etsoc_ddr_region_map.h:20,36`;
  `et-common-libs/include/system/layout.h:227-253`;
  `device-minion-runtime/src/MasterMinion/src/config/mm_config.c:74-92`;
  `device-minion-runtime/src/MasterMinion/include/config/mm_config.h:102`;
  `et-driver/et-soc1-pcie.c:1675-1701`; `et-driver/et_p2pdma.c:80-81`.
  Maximum existing BAR0 DRAM length: installed DDR minus `0x4001000`.
- **B3:** `et-driver/et_pci_dev.c:52-73`;
  `et-driver/et-soc1-pcie.c:633-666,1931-1947,2580-2612`;
  `et-driver/et_pci_dev.h:33-39`;
  ServiceProcessorBL2 `driver/pcie_configuration.c:377-379,452-465,724-739`;
  Linux `drivers/pci/pci-sysfs.c:1054-1075` and
  `kernel/resource.c:1771-1833` (not an inspection of the host's live kernel).
- **L1:** Linux `arch/riscv/include/asm/barrier.h:22-30`;
  `arch/riscv/include/asm/mmio.h:101-145`;
  `Documentation/driver-api/device-io.rst`.
- **L2:** Linux `Documentation/networking/tuntap.rst`;
  saved build `.config:640,819,849,1388`.

Only documentation was authored in the repository. Source references,
footprint arithmetic and documentation consistency were checked. No
network interface, packet ring, BAR mapping, driver, firmware or test
program was created or modified.
