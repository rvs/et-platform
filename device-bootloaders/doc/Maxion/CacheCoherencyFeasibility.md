# Maxion host transport: phase-1 cache-coherency audit

Date: **2026-10-09**. Status: **offline audit complete; no implementation or
hardware validation performed**.

## Executive decision

**Do not implement a continuously shared, cached BAR0/DRAM ring using the
current Linux image and ordinary barriers.** There is affirmative evidence of
missing I/O coherence, not merely an absence of testing:

1. Archived **RTLMAX-530** explicitly describes PCIe transfers, including
   non-DMA accesses, as not back-invalidating Maxion L1/L2. The inspected RTL
   independently routes BAR0 traffic to distributed L3/DRAM, outside the
   Maxion coherence manager. Internal four-core coherence is a different
   property. [A1, R1-R3]
2. Both DRAM aliases are cacheable in Maxion L1/L2. The `0xC0...` alias bypasses
   L3, **not L1/L2**. Generic Linux "uncached" mappings do not override this
   hardware attribute for the recorded boot inputs. [M1, R4, L1-L2]
3. The audited Linux build has no effective Maxion DMA cache-maintenance
   implementation. Its generic CMO alternatives remain NOPs for the saved DT;
   compiling Zicbom support does not make the extension available. [L1]
4. Actual Maxion flush instructions and completion workarounds were recovered.
   They operate on the issuing hart's **L1, toward L2**, not on the complete
   host-visible hierarchy. Separate shared-L2 maintenance is necessary. The
   existing firmware helper is a destructive reset/staging facility, not a
   live buffer-handoff API. [A2-A4, R5-R6, F2]
5. The LR/probe store-loss erratum is a separate four-core qualification
   blocker. There is an archived report of it occurring under Linux on
   ET-SoC-1 silicon. A successful boot or RAM-copy test does not waive it.
   [M2, A5]

**This does not rule out a PCIe transport.** The most promising first candidate
is genuinely uncached shared storage: the dedicated host-Maxion mailbox for
control and, if reservation/permissions/mapping can be established, **Minion
scratchpad (SCP) bounce buffers** for payloads. These endpoints are not exposed
by the current BAR mappings. Ordinary PU scratch SRAM is *not* interchangeable:
the audited PCIe source map has no route to it. [R7, F1, A1]

No design is approved for hardware use by this report. No bandwidth estimate
is established.

## 1. Scope, provenance and evidence strength

Work performed: local source/manual/archival-record inspection, static DT and
binary inspection, source fingerprints, and read-only public Linux
documentation retrieval. No SSH, UART reader, PCI resource access, register
read, ownership-guard invocation, reset, DMA, build or executable probe.
Documentation is the only repository change.

The user-owned console was not accessed. The ownership guard was deliberately
not run because it accesses the hardware host.

Source labels used below:

| Label | Exact source basis |
|---|---|
| `P` | This platform repository before the audit commit: `89e1b4f3befb67cdfaf3ec0f8b43d4cdfb5915f2` |
| `B` | Historical bring-up tree `e3d498c4ad689b1fdb1af5665c8cb2f222270d75`, inspected with `git show`, not restored |
| `K` | `/tmp/mx/repro/linux`, Linux **6.12.112**, and sibling `linux-build` |
| `O` | `/tmp/mx/repro/opensbi` and generated build under `/tmp/mx/repro/out/opensbi-jump` |
| `U` | Saved October 6 session `/var/lib/shelley/work/logs/mxlinux-user-session.V8uDaC` |
| `R` | User-provided local RTL root `/home/github/esperanto/esperantotech/esperanto/esperanto-soc/rtl`, repository revision `f7c40b591dca644f5e593c3633a7a32606a861ea` |
| `M` | Local `et-man` revision `5fe80a34e9e1b799d0378968c5f76352b4ba7e55`; PDFs also available under `/tmp/et-man` |
| `A` | Read-only primary Atlassian export `/archive/atlassian`; local indexed renderings under `/var/lib/shelley/work/atlassian-index/text` |

**Source-established** means observed in these files, not measured on the
running card. **Historical** means a cited earlier engineering or silicon
report, not a reproduced result. **Inferred** conclusions are identified.
**Unresolved** requirements are not silently treated as working.

The functional RTL, original/BIST selection and deployed silicon/netlist were
not independently matched. Cache/NoC/probe register values were not read.
Only wiring/behavior facts, identifiers and references are recorded; no
proprietary RTL listings or attachments are copied into this repository.

The saved **`U/linux.dtb`** is the Linux launch DT. In contrast,
`/tmp/mx/repro/out/etsoc1-maxion.dtb` describes the small hello payload and must
not be mistaken for Linux's memory description. The saved Linux DT precedes
OpenSBI's relocation/fixups; this audit is not a live DT/page-table dump. [L1]

## 2. Coherence and routing matrix

| Access | Source-established path | Consequence |
|---|---|---|
| Host BAR0 read/write, low DRAM | PCIe AXI master, PCIe NoC, main mesh, Shire-cache **L3-side** ordinary Read/Write, then memory on miss/eviction | Does not enter Maxion's internal coherence manager or snoop its L1/local L2 |
| Maxion cached low-DRAM access | Private L1/internal TileLink coherence manager, outward AXI/ETL, I/O-shire **L2-side** cache, PU NoC, distributed L3/memory | Upper-cache data can be newer than the host-visible lower level |
| Maxion cached high-DRAM access | Same private/local caches; high-alias route goes toward memory after local L2 | Bypasses distributed L3 but retains the original L1/L2 coherence problem |
| Internal Maxion coherent-client access | Internal coherence manager probes the other coherent clients, subject to probe configuration | Not evidence of PCIe participation |
| PCIe/PU/SPIO DMA | Distinct engines/requesters and address restrictions | Archive documents the same broad lack of back-invalidation; this audit does not validate each engine's route, attributes or completion |

The PCIe ingress is ordinary AXI, without an ACE snoop channel. The
instantiated source bridge has ACE-lite conversion disabled and no coherent
ranges. Shire-cache L3 and local-L2 ingress use different allocation/address
classes even though they share cache implementation code. The Maxion
memory-facing interface is an AXI **master**, not an incoming host-coherence
port. [R1-R3]

The common lower-level storage may provide a useful **shared point of
visibility**. In particular, a correctly synchronized low-alias design might
only need to reach common L3, not force every byte into DRAM. This is a
candidate contract, not an established end-to-end completion guarantee.
Mixing a host low/L3 view with a Maxion high/L3-bypass view introduces another
visibility problem and is not a shortcut. [A1, R2-R3]

The current firmware programs BAR0 to device address `0x8004001000` plus the
host offset, up to the installed-memory limit. Its 32-GiB prefetchable BAR
advertisement is neither the exact valid mapped length nor a coherence
property. Linux RAM `[0x8600000000,0x8640000000)` corresponds to BAR0 offsets
`[0x5fbfff000,0x63bfff000)` under that mapping. [F1]

### Probe-disable is not a cure

The PRM describes `MAXSHIRE_DEFEATURE_PROBES` as a single-core/coherence
defeature. The generated broadcaster provides a more precise boundary:
recognized internal coherent-client requests suppress their peer probes when
the bit is set, but unmatched sources already on the internal TileLink bus
still use the all-client probe path. PCIe BAR0 does not feed that bus. Thus:

- clearing the bit does not make BAR0 coherent;
- setting it is not a proven "disable every possible probe" workaround;
- a one-online-CPU kernel is not equivalent to holding other cores in reset;
- this report does not approve changing the bit. [M1, R3, A5]

## 3. Physical memory attributes and uncached candidates

The generated Maxion memory-map metadata marks
`[0x8000000000,0x10000000000)` cacheable. The TLB's physical-address predicate
independently agrees. This includes both DRAM aliases; it is **not** a claim
that this entire 512-GiB classification interval has installed backing RAM.
The lower MMIO interval `[0x10000000,0x8000000000)` is marked non-cacheable.
Physical decode, permission, storage type and access-width restrictions still
have to be checked for each target. [R4]

| Candidate | Maxion attribute / PCIe route | Current disposition |
|---|---|---|
| Low DRAM `0x80...`, including Linux RAM | L1/L2/L3-capable; existing BAR0 route | Not hardware-coherent with host |
| High DRAM `0xC0...` | L1/L2-capable; L3-bypass route | Not an uncached Maxion alias |
| PC-MX mailbox `[0x30001000,0x30002000)` | CPU-uncached; PCIe NoC route to mailbox SRAM exists | Strong control-buffer candidate, but **not currently BAR-mapped**; ownership/permissions unverified |
| Enabled Minion SCP windows within `[0x80000000,0x100000000)` | CPU-uncached; PCIe routes exist for mapped per-shire windows | Payload-bounce candidate after SP permissions, allocator reservation, BAR exposure and ordering/access-width review |
| Ordinary PU scratch SRAM, e.g. `[0x20010000,0x20020000)` | CPU/PU-side SRAM route exists; **PCIe ingress range is absent** | Old eMMC workaround is not a host-PCIe solution here |
| `R_PU_STATIC`, `[0x14000000,0x14040000)` | Audited PU route targets debug-static, not ordinary scratch SRAM; PCIe ingress range absent | Do not assume ordinary payload-RAM semantics from the name |

Current BAR2 exposes **PC-MM**, **PC-SP**, and PCIe-trigger windows only.
Reusing those windows would collide with the existing management ABI.
An iATU translation alone cannot create a missing NoC route. Route presence
also does not prove active access grants or availability of the storage.
The I/O-shire's SCP partition is configured to **zero**; it is not spare
scratchpad interchangeable with an enabled Minion SCP allocation. [F1, F3, R7]

Historical corroboration is unusually useful here:

- `RTLMAX-530` specifically distinguishes PCIe-accessible mailbox/SCP from
  ordinary PU SRAM, which PU DMA can reach.
- `SW-18951` reports that a **64-KiB PU-SRAM SDMA bounce buffer** allowed an
  eMMC ext4 rootfs mount on November 28, 2023. That was not a successful
  cached-DDR/PCIe experiment.
- The later suggestion to maintain DDR buffers was proposed code, not a
  validated general Linux DMA implementation. Its example omits the final
  VA invalidation required by the erratum.
- `SW-17368` requests a host-Maxion mailbox/VQ interface but is still an
  open task in the archive, not evidence that such a transport exists. [A1, A6]

## 4. Actual maintenance primitives

The recovered Maxion instructions must not be confused with the different
SP/Minion cache-operation ISA.

| Primitive | Recovered contract | Limits |
|---|---|---|
| Maxion FlushVAR, CSR `0x81D` | CSRRW-encoded VA operation; one originating-L1 line, dirty writeback plus invalidation; load-style translation/fault behavior | Reaches L2; completion workaround required |
| Maxion FlushVAW, CSR `0x81E` | Corresponding write/store-fault variant | R/W does **not** mean clean versus invalidate |
| Maxion FlushAll, CSR `0x81F` | Entire originating L1D; archived zero-source/destination form | Not all harts, shared L2 or distributed L3 |
| Maxion Prefetch, CSR `0x81C` | Recognized custom operation | **Do not use:** hangs under erratum 3.18 |
| Shared-L2 index Flush, opcode 2 | ESR state-machine sweep; dirty writeback toward L3, retaining L2 validity | Whole configured bank/partition, not an address+length API |
| Shared-L2 index Evict, opcode 3 | ESR sweep; dirty writeback plus invalidation | Same broad scope; no private-L1 maintenance implied |
| Standard fences, `fence.i`, `sfence.vma` | Ordering, instruction-cache or translation facilities | Not replacements for missing D-cache writeback/invalidation |

Maxion DV traces describe **64-byte L1 lines**, and the archived hierarchy
describes 64-KiB L1D/32-KiB L1I. The VA operations' basic one-line scope and
dirty-writeback behavior are corroborated by the design records. No separate
pure clean-only or dirty-discard invalidate-only Maxion instruction was
established. [A2-A4, R5]

**Access/form:** the archived MAS screenshot for FlushVAW specifies **URW**,
CSRRW-only, a VA source operand and an unchanged destination register.
Generated decode recognizes the custom CSR group and clears the ordinary CSR
command. Generic CSR read/modify/read-result assumptions are unsafe;
ordinary CSR reads were reported illegal. This is documentation/source
evidence, **not U/S/M execution validation on this card**, and does not turn
ESR access into an approved Linux interface. CSR indexes are not byte
addresses and must not be multiplied by eight. [A2, R5]

### The L1 completion workaround is real, but limited

Erratum **3.22** / `RTLMAX-525` reports that flush completion does not await
TileLink ReleaseAck. Adding a fence alone was tried and failed in DV.
The provided generated FlushUnit has writeback-request readiness, but no
ReleaseAck input; its state transition corroborates that finding. [M2, R5]

The documented sequences, **for review rather than execution**, are:

- **VA:** flush VA A; load A; fence; flush A again to invalidate the refill.
- **All L1:** flushall; load a safe mapped address for each of the four L2
  banks; fence; VA-flush the four refill addresses.

The September 22, 2022 update explains that the loads bring preceding
writebacks into the L2 ordering domain. The final invalidations matter.
It does not claim that this alone drains the shared L2 to a PCIe-visible
point. Earlier October 2021 slides saying no flushall workaround existed
are superseded; conversely, the older design intention of automatic
serialization does not supersede the defect. [A3, M2]

Do not assume adjacent addresses select four different banks, batch arbitrary
ranges using only one drain load, use MMIO for the loads, or omit the final
invalidation. Bank selection, stable mappings, line ownership, refills,
other harts and external completion are additional requirements.

### Shared-L2 machinery and existing firmware are different contracts

The index state machine has real synchronization machinery: it marks L2 busy,
stalls new L2-side allocation, waits for earlier L2 request entries, traverses
the configured indexes, then emits a sync that waits for its FSM request
entries to clear. It can also return idle after an abort. This is **not** the
same missing-ReleaseAck mechanism as the private L1 flush unit. It does not
prove a complete software handoff, all-hart quiescence or downstream
visibility under every route/configuration. [R6]

Accordingly, this audit does **not** establish that the L2 hardware intrinsically
requires resetting cores. It establishes that the **existing software helper**
is documented and used only with cores in reset, and supplies no live buffer
ownership/rendezvous contract.

The historical helper:

- sweeps all four I/O-shire L2 banks while all four Maxion cores are in warm
  reset, leaving the uncore running;
- polls state IDLE before/after each operation with a finite iteration bound;
- returns failure if a bank wait fails, but **`Maxion_Stop()` discards that
  result and STOP's service response remains successful**;
- does not establish preservation of dirty private-L1 data through reset;
- does not explicitly sweep distributed L3.

Thus its acknowledgement is not a cache-completion guarantee. It is useful
historical evidence for destructive image staging, not a live DMA hook.
No change to this behavior was made. [F2]

The similarly named SP `cache_flush_ops.h` routines evict **SP-local** lines
using ROM loads. Minion CacheOps/TensorWait and Minion `CACHE_INVALIDATE`
are also not Maxion maintenance APIs. [F4, M1]

## 5. Linux/OpenSBI findings for the recorded image

| Area | Source/artifact result |
|---|---|
| Feature selection | Kernel compiles Svpbmt/Zicbom support; saved Linux DT advertises neither, and has no CBOM block-size property |
| Streaming-DMA maintenance | No Maxion vendor callbacks; CMO default sites remain NOPs for these boot inputs |
| Uncached mapping | `_PAGE_IO`, `_PAGE_NOCACHE`, `_PAGE_MTMASK` alternatives supply zero without recognized support; `pgprot_noncached`, `pgprot_dmacoherent` and `ioremap` cannot turn this DRAM uncached |
| Device coherence flags | This build defaults DT devices to DMA-coherent. That is a software assumption, not snoop discovery. Marking a device noncoherent warns about missing support but does not install a fix |
| Reservations | `reserved-memory`/`no-map` can control ownership/direct mapping; neither changes PMA nor reserves against SDK/MM |
| Firmware services | No Maxion vendor cache/PMA SBI provider or Linux cache driver found; generic vendor-extension framework and RFENCE are not such services |
| Addressability | All Linux RAM is in `[0x8600000000,0x8640000000)`; identity DMA needs 40 address bits. Saved boot has no DMA32 RAM and failed initial SWIOTLB allocations |
| Transport support | PCI/NTB and virtio PCI/MMIO transports are not enabled/provided by the audited configuration/DT; modules are disabled |

These effective-operation conclusions are derived from saved inputs, source
feature-selection paths and static binary inspection, not live patched-kernel
text. Missing multiletter ISA extensions must not be deduced solely from
`misa`, and manually adding them to the DT would not manufacture hardware.
[L1-L5]

Linux supports noncoherent DMA on suitably implemented platforms. The problem
here is the **missing applicable implementation and hardware contract**, not
a general Linux prohibition. `dma_alloc_coherent()` returning an address or
successfully setting a 32-bit DMA mask is not proof of coherence or
reachable allocations on this high-only platform. Host BAR offsets,
device physical addresses, host DMA addresses and Maxion `dma_addr_t` values
are distinct address domains. [L1-L3]

### Consequences for virtio and NTB

Virtio's DMA-API path allocates rings as coherent memory and maps payloads as
streaming DMA. Split-ring fields use ordinary shared loads/stores and
barriers, not per-entry cache invalidation. The legacy/bypass path can avoid
DMA synchronization entirely. Negotiating `VIRTIO_F_ACCESS_PLATFORM` is
therefore necessary for some designs but is not a cache-coherency fix.
[L4]

NTB transport similarly allocates coherent receive memory and maps peer
windows; it does not provide the absent Maxion cache implementation.
Both frameworks remain useful upper layers **after** a valid memory,
peer-address and notification contract exists.

## 6. Errata and ownership constraints that remain independent

**Store loss, not merely stale reads:** erratum 3.33 / `RTLMAX-635` describes
dropped stores involving an LR-created E-state cache line and probes. The
April 2, 2024 record reports a Linux/silicon occurrence and gives **avoid LR**
as the workaround. The current kernel and historical bring-up probe use
LR/SC. Per-buffer ownership does not by itself remove a CPU/cache erratum;
neither uncached transport buffers nor disabling some probes qualify the
rest of four-core Linux. [M2, A5, F2]

Additional relevant restrictions:

- Erratum 3.27: do not assume capacity eviction clears LR reservations; its
  clock-dependent workaround cannot be imported to unverified clock settings.
- Erratum 3.34: a future S-to-M cache service must account for its VM-to-bare
  transition fence/PMP requirements, separately from flush completion.
- Errata 3.23/3.30/3.31: safe trap vectors and mapped RAM matter; faults/PMP
  are not a guarantee that speculative or unauthorized MMIO has no effects.
- Scratchpad transport needs its own ordering review. Shire-cache errata
  4.6/4.7 concern specific remote SCP writearound/eviction modes; do not use
  those modes or import their workarounds indiscriminately.

Linux's DRAM window, OpenSBI's update-scratch footprint and the relocated
DTB, not just a new transfer pool, occupy host-managed/update memory.
Exclusive use is still required until ownership is enforced across those
regions. Linux-only reservations,
`--exclusive` acknowledgement and a BAR mapping are not cross-stack locks.
SCP and mailboxes likewise need explicit ownership; an unused-looking
address is not a reservation. [F5]

## 7. Candidate handoff contracts, with missing pieces explicit

These are analysis results, **not approved instruction sequences or commands**.

### A. Cached low-DRAM transport: possible research path, not ready

For a Maxion-produced buffer, the conceptual order would be:

1. Obtain exclusive cache-line ownership and stop relevant writers/refills.
2. Complete necessary private-L1 writebacks on every relevant hart using the
   erratum-safe operations, including the final invalidations.
3. Perform the required shared-L2 maintenance and establish completion to the
   common host-visible point, likely L3 for matching low-alias routes.
4. Publish completion through an independently trustworthy control channel.

For host-produced data, stale **dirty** CPU/L2 copies must be dealt with
*before* host writes, not just invalidated after the transfer. The host must
complete/order its posted writes before publication. CPU reacquisition must
exclude stale/speculative refills, and must never write old dirty data back
over new host contents.

Unresolved: a usable live Linux interface; all-hart/range ownership and alias
rules; safe shared-L2 maintenance/error/completion protocol; costs/collateral
scope of whole-bank sweeps; control-memory visibility; LR/probe qualification.
No verified end-to-end range-safe implementation was found.

### B. Uncached mailbox plus SCP bounce buffers: preferred next candidate

Reserve and expose genuinely shared CPU-uncached storage. The producer fills
it with the correct I/O accesses, completes/orders those accesses, then
publishes; the consumer copies data into its **own** memory before returning
ownership. Host and Maxion would not simultaneously share cached Linux DRAM.

This avoids relying on a newly implemented multi-level D-cache handoff for
every transfer. It still requires:

- mailbox and Minion-SCP allocation/access grants;
- an agreed BAR/iATU layout compatible with the management stack;
- supported widths and ordering/posted-write completion, including SCP modes;
- bounded buffers, reset generations, safe publication and backpressure;
- later correctness tests and measurement of copying/uncached-access cost.

It is a potential simpler **correctness baseline**, not a claim of high
bandwidth or drop-in virtio compatibility. The ordinary PU-SRAM/eMMC solution
cannot be substituted for PCIe-reachable storage.

## 8. Recommended next gate

**Do not start by testing whether barriers or current DMA APIs make cached
BAR0 sharing coherent. Static evidence already rejects that premise.**

Before a separately authorized test image/hardware window:

1. Select **one** genuinely shared uncached target: PC-MX for initial control;
   a specifically reserved Minion SCP window for a later payload pool.
2. Resolve its SP/MM ownership, enabled backing storage, access permissions,
   cacheability, byte-access rules and compatible host mapping.
3. Define the exact host and Maxion I/O-ordering/publication contract.
4. Decide how to contain the independent LR/probe risk; do not promise
   production-safe SMP based on a transport-only experiment.
5. Review the minimal test image, ownership guard/UART handoff and approved
   recovery procedure before any hardware action.

If cached DRAM remains a requirement, complete the missing live L1/L2
maintenance contract first. Further DMA-engine/outbound-host-memory or
NTB-controller work remains a separate feasibility task.

## 9. Evidence index

References below are locators, not executable recipes. `R/core` abbreviates
`ioshire/maxshire/maxneigh/maxion/tile/orig/boom.system.TestHarness.ETSoCConfig.v`.

### Primary manuals and archive records

- **M1:** PRM section 15.7, tables 15-98/99, PDF viewer pp.553-555
  (agent-specific PMAs); section 15.2.3.19/table 15-50, p.435 (probe control);
  section 15.4.1/table 15-81, pp.499-500 (index-cacheop ESRs); chapter 8,
  pp.243-244 (Minion/SP, not Maxion, cache ISA).
- **M2:** *ET-SoC Errata*, body sections 3.18 p.60; 3.22 pp.64-65;
  3.27 p.70; 3.33 p.76; 3.34 p.77; 4.6-4.7 pp.84-86. Pages are 1-based
  PDF viewer pages. Its TOC has stale chapter numbering; use body headings.
- **A1:** `jira/RTLMAX/RTLMAX-530.md`, lines 12-35, 80-90, 105-154;
  primary issue/comments at `A/jira/issues/RTLMAX-530/`. Especially comments
  110993 (2021-10-01), 123295 (2022-08-18), 123820 (2022-09-13).
- **A2:** `jira/ARCHSIM/ARCHSIM-37.md:77-138`; `ARCHSIM-97.md:1-26`;
  `ARCHSIM-629.md:14-29`; `ARCHSIM-652.md:11-45` and primary attachment
  `14791_image-2021-08-04-11-14-55-118.png`; `DOC/DOC-160.md:31-53`;
  Confluence page **177373398**, *D$ Flush Ops*, under indexed space
  `139146227`.
- **A3:** `jira/RTLMAX/RTLMAX-525.md:65-83,285-337,366-415`, including
  comments 109739 and 124072; `RTLMAX-527.md:146-205`.
  Older attachment `15125_war_room_RTLMAX-525-2021-10-22.pptx` is not the
  final flushall-workaround status.
- **A4:** `jira/RTLMAX/RTLMAX-490.md:46-52,112-128,148-154`;
  `RTLMAX-489.md:37-39,101-142,187-189` (L1 scope, L2 opcodes/semantics,
  historical broadcast fix rather than a new A0 defect claim).
- **A5:** `jira/RTLMAX/RTLMAX-635.md:12-24`; Confluence page **3217326082**
  lines 63-65 (historical release-all-cores boot requirement).
- **A6:** `jira/SW/SW-18951.md:410-436,517-530,558-646,648-779`;
  Confluence page **3270770966**, *Linux kernel patches*, v16,
  2024-01-02; `jira/SW/SW-17368.md:1-24`. Archive suggestions are not
  the same as tested downstream patches.

Archive `.md` locators are relative to the indexed `text` directory from
section 1. Primary JSON exports/attachments were inspected locally; they
are not copied here. Do not transfer ET-SoC-2/GPD coherence capabilities or
workaround changes to ET-SoC-1.

### Firmware and host helper

- **F1:** `P/device-bootloaders/src/ServiceProcessorBL2/driver/pcie_configuration.c`,
  lines 384-418, 666-713; `P/etsoc-hal/src/noc_reconfig_pshire.c:6-98`;
  `P/etsoc-hal/include/hwinc/hal_device.h:119-120,167-172`.
- **F2:** `B/device-bootloaders/src/ServiceProcessorBL2/driver/maxion_configuration.c:341-425`;
  `B/.../services/maxion_service.c:37-76`;
  `B/device-bootloaders/src/Maxion/Bootrom/bootrom.S:248-264,355-367`.
  Read the historical contents with their revision, not current-tree lines.
- **F3:** `P/.../driver/maxion_configuration.c:75-137`; current index opcode
  definitions in `P/device-minion-runtime/src/MachineMinion/include/shire_cache.h:20-81`.
- **F4:** `P/.../include/cache_flush_ops.h:13-129`;
  `P/.../driver/bl2_cache_control.c:650-795,874-891`;
  `P/.../services/firmware_loader.c:343-373` (SP-specific high-alias use).
- **F5:** `B/device-bootloaders/doc/Maxion/MaxionBringup.md:62-90,200-227,465-489`;
  `B/device-bootloaders/src/Maxion/linux/etsoc1-maxion-linux.dts:13-20`;
  `/var/lib/shelley/work/et-dev/host/et-maxion:140-174` (staging WC writes
  and UC readback, not a live queue-publication primitive).

`P/.../` and `B/.../` in F2-F4 denote the ServiceProcessorBL2 directory named
in F1, at their respective current-audit and historical revisions.

### Decisive local RTL locators

- **R1:** `pshire/pshire_noc.v:129-170,1600-1640,2030-2063`;
  `pshire/pshire_meshstop.v:166-168,251-293`;
  `mesh/stableNoCpcie/ns_noc_io_pcie_fabric_modules.v:13273,13287-13289,13342,13368`;
  `mesh/stableNoCpcie/noc_registers.csv:726,732,752`.
- **R2:** `shire/shire_cache/shire_cache_mesh_slave_axi_port.v:210-251,355-360`;
  `shire_cache_bank_l3_slave.v:90-104`;
  `shire_cache_bank_reqq_alloc.v:370-376,422-425,491-501`;
  `shire_cache_bank_reqq_entry.v:1679-1708,1761-1795,3324-3342`.
  The latter three short names are in the same `shire/shire_cache` directory.
- **R3:** `ioshire/maxshire/maxneigh/maxion/maxion.v:53-74,98-125`;
  `ioshire/maxshire/maxneigh/maxneigh.v:176-179,229-232`;
  `ioshire/maxshire/top/maxshire_sc_bridge.v:98-108,135-170`;
  `R/core:1275198-1275203,1275314-1275347,1275383,1311214,1312291-1312327`;
  `mesh/stableNoCiospu/noc_registers.csv:462,477,2016,2031`.
- **R4:** Generated `tile/json/boom.system.TestHarness.ETSoCConfig.memmap.json`,
  `mapping` entries for `memory@8000000000` and `mmio-port-axi4@10000000`
  (relative to the `maxion` directory in R3);
  `R/core:128004-128035,128551,129200`.
- **R5:** `R/core:890289-890361` (decode/CSR gates);
  `115820-115858,116552-116554` (FlushUnit);
  `123394-123395,123482` (ordinary memory ordering).
- **R6:** `shire/shire_cache/shire_cache_pipe_idx_cop_sm.v:519-575,607-642,708-754`;
  `shire_cache_bank_reqq_alloc.v:116-195,253-258` in the same directory
  (busy/allocation gates and sync). End-to-end silicon completion was not tested.
- **R7:** PCIe source-map `mesh/stableNoCpcie/noc_registers.csv:718,747`
  and instantiated address/mask table in R1 (38 ranges);
  `mesh/stableNoC/noc_registers.csv:15512,15534,15698`;
  `mesh/stableNoCiospu/noc_registers.csv:791,2211,2216`;
  `ioshire/top/ioshire_top.v:5476,5493,6059,6063,6098-6104`;
  `ioshire/pu/dbg/pu_dbg.v:891-921`;
  `ioshire/pu/top/orig/pu.v:2524-2548`;
  `ioshire/common/scram/scram_axi.v:16-19,211-236,939-946`;
  `shire/shire_cache/shire_cache_bank_reqq_alloc.v:360-367,493-501`;
  `shire/shire_cache/shire_cache_pipe.v:808,814,929-945`.

For these references, `stableNoC` resolves to
`noc_m_stamped_6x8_8l_34sh_8mc_1io_1ps_v2_7_rtlmin_5877`,
`stableNoCpcie` to `noc_io_pcie_2x4_2l_vpcie_v9`, and `stableNoCiospu`
to `noc_io_pu_2x5_2l_vpu_v11`. Some older generated HAL maps use different
entry numbering; the RTL table versions above were used for routing.

### Linux, OpenSBI and saved boot evidence

- **L1:** `K/arch/riscv/mm/dma-noncoherent.c:18-57,69-156`;
  `arch/riscv/include/asm/errata_list.h:61-120`;
  `arch/riscv/kernel/cpufeature.c:76-88,774-830,859-867,969-1013`;
  `arch/riscv/kernel/setup.c:326-334`; `arch/riscv/mm/cacheflush.c:111-168`.
  Saved `U/linux.dtb` CPU properties; `U/usb3.log:50-51,68,80-105,138-147`.
  `/tmp/mx/repro/linux-build/.config:308,329-359,640,998,2026-2029,3006-3023`;
  `/tmp/mx/repro/linux-build/vmlinux` device-sync NOP sites
  `0xffffffff8000cf22..0xffffffff8000cf32`, CPU-sync sites
  `0xffffffff8000cf6c..0xffffffff8000cf7c`.
- **L2:** `K/arch/riscv/include/asm/pgtable-64.h:113-167`;
  `arch/riscv/include/asm/pgtable.h:182-198,632-654`;
  `mm/ioremap.c:15-55`; `kernel/dma/mapping.c:505-513`;
  `drivers/of/of_reserved_mem.c:141-156`; `kernel/dma/coherent.c:38-64,369-409`.
- **L3:** `K/drivers/of/address.c:1000-1018`; `drivers/of/device.c:129-168`;
  `kernel/dma/direct.c:47-76,118-159,206-305,566-586`;
  `include/linux/dma-direct.h:20-54,81-134`; `kernel/dma/direct.h:56-123`.
- **L4:** `K/drivers/virtio/virtio_ring.c:280-341,365-408,443-457,685-695,839-849`;
  `include/linux/virtio_ring.h:25-47`; `include/linux/virtio_config.h:211-217`;
  `drivers/ntb/ntb_transport.c:818-832,896-917,1331-1342`.
- **L5:** `K/arch/riscv/include/asm/dma-noncoherent.h:12-26`;
  `arch/riscv/mm/cache-ops.c:8-17`; `O/platform/generic/platform.c:153-157,256-262,337-351`;
  `O/lib/sbi/sbi_ecall_vendor.c:35-45`; `O/lib/sbi/sbi_ecall_rfence.c:32-74`;
  `O/lib/utils/cache/fdt_cache.c:75-88`; generated OpenSBI files
  `/tmp/mx/repro/out/opensbi-jump/platform/generic/platform_override_modules.carray.c`
  and
  `/tmp/mx/repro/out/opensbi-jump/platform/generic/lib/utils/cache/fdt_cache_drivers.carray.c`.

Unprefixed Linux paths in L1-L5 are relative to `K`. The source/execution
distinction matters: stored NOPs plus the recorded feature-selection inputs
establish the software-path inference, not a current remote-memory inspection.

Public API references also checked: Linux v6.12 *DMA-API-HOWTO*, *Bus-Independent
Device Accesses*, and *Accessing PCI device resources through sysfs*.
They distinguish coherent versus streaming buffers, cache-line ownership,
ordering versus posted-write completion, and `resourceN_wc` mappings.

## 10. Reproducibility fingerprints

SHA-256; identities only, no binaries or proprietary sources copied:

| Artifact | SHA-256 |
|---|---|
| `linux-build/.config` | `0d509c662a5ef0fecd45ccf6e077be0ff0a404ea2d5bc34930b0f01125f8d3a2` |
| `linux-build/arch/riscv/boot/Image` | `021abfb91d6a6c82b9195ef57f4dc65e1612abeab9dc3f1570a3876c6166bbec` |
| `/tmp/mx/repro/out/fw_jump.bin` | `97252e0c8dbd66b38950d14a89f3bfdedd994727ee22dc1f2652144cde23ba18` |
| `U/linux.dtb` | `ef91595875d9e9cfa67350be4f157e9d0b7e76130a141be986696db53a0b8c62` |
| Generated core RTL `R/core` | `ef2c02bb48c1d45adc6a4461c6b39f75bd035c8450fa8b2704ca345abb7b1a2e` |
| Generated Maxion memory-map JSON | `66162c53ada62a6d0417d1a84ea60d52a339eb2264543cf723a5b5184fb268dc` |

The generated core's local `tile/VERSION` identifies
`a0d2a38deaa3b53acf7c7df41d42847b5ce0a74b`.
These fingerprints aid review; they do not identify the live ASIC netlist
or prove the user's current runtime has remained unchanged since the saved boot.
