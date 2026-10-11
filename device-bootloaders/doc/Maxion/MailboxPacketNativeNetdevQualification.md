# Native IP netdev: bounded hardware qualification

**October 10, 2026 (PDT).** The explicitly authorized, sole-operator run
deployed the [native frontend](MailboxPacketNativeNetdev.md) on both endpoints.
Two fresh cold sessions passed on the same board, with **one guest Linux CPU,
IPv4, MTU 1500 and 250-us polling**. This is development-link qualification,
not production certification, PCIe capacity or a general silicon-ordering proof.

The final operator check was **18:14:12 PDT
(`2026-10-10T18:14:12-07:00`)**: Maxion stopped, firmware default-SKIP,
both packet/native parameters `N`, no packet endpoint or native interface,
no test owners/namespaces, and all four UARTs free. The **tested native-capable
host module is installed**, default off; the former module is preserved.
This is a timestamped handoff, not a perpetual assertion of live state.

## Configuration and invariants

- Host: `esperanto-soc5`, existing `ET` PCI owner, device `0000:01:00.0`,
  kernel **5.15.140-release-94a7f6a-81353a4**. The module was built on that
  host against its exact headers, not substituted from the Linux 6.8 build.
  Its GCC **9.4.0** versus kernel GCC **11.4.0** warning is retained.
- Guest: Linux **6.12.112-etsoc1-maxion**, `maxcpus=1`, online CPU `0`,
  trusted fresh bootstrap entropy and the existing **9,330,000-Hz** DT.
  Host-timed guest sleeps of 10/30 seconds measured 9.999522/29.999263 seconds.
  This checks timer interpretation, not Maxion CPU frequency.
- Host `mx_packet=1 mx_packet_netdev=1 mx_packet_poll_us=250`; guest
  `et_mx_packet.netdev=1 et_mx_packet.poll_us=250`. Both interfaces started
  down and unaddressed. The host `etmx0` was renamed `mxp0` **inside its
  isolated namespace** to reuse the frozen socket helpers.
- Each test namespace contained only loopback and its native interface, with
  documentation peer-only addresses/routes, no uplink/default route,
  forwarding or test NAT. Host IPv6 was disabled there; guest CONFIG_IPV6=n.
  Boot-A read-only feature queries found **rx-gro alone active** on each endpoint;
  native software defaults were retained, not forced to match TUN settings.
- There was **no userspace TUN bridge**. Control fds remained available while
  ordinary Linux IP sockets used the native interfaces.
- Driver/helper code remained exactly that of `e8f271d` throughout testing.
  The portable core, ABI, CRC/session/generation checks, word-sized accesses,
  barriers/drains, SRAM allocation and firmware were unchanged. No DMA,
  interrupt allocation, SMP or new shared-memory target was introduced.

Exclusive memory ownership remained mandatory. No SDK allocation/OTA ran
alongside guest Linux. The old qualified sources, images and archives were
preserved; all new work used separate directories.

## Verified application goodput

The canonical `qualification/mxp-bandwidth.c` was unchanged and ran in **TCP
mode only**. Each pair required both original process successes, exact useful
TX/RX and independently verified/peer-verified totals, matching run IDs, EOF/
completion checks, and parent-held control-fd snapshots bracketing the pair
with the same healthy UP/UP session and zero faults.

Primary time is the actual host's CLOCK_MONOTONIC interval before GO through
verified useful data and peer DONE. Setup is excluded; mandatory final
completion/EOF checks remain untimed postchecks. Duplex sums both directions'
useful bytes over **one common host makespan**, not separate one-way peaks.

Decimal **Mbit/s**, median **[minimum–maximum]**, three trials per row:

| Useful size per active direction | Mode | Native result |
|---|---|---:|
| 4 MiB | Host → guest | **4.861514 [4.850647–4.864872]** |
| 4 MiB | Guest → host | **4.117935 [4.115923–4.118625]** |
| 4 MiB | Duplex aggregate | **5.036891 [5.032808–5.037025]** |
| 16 MiB | Duplex aggregate | **5.038779 [5.037815–5.039184]** |

All **12 pairs**, totaling **144 MiB** of useful data counted once via host
TX+RX, passed. The 4-MiB matrix accounts for 48 MiB; the three larger duplex
pairs account for 96 MiB. No failed/partial pair was included.
These finite samples are not indefinite-service or sustained-maximum claims.

For context only, the [earlier optimized adaptive250 TUN run](MailboxPacketPerformance.md)
reported 4-MiB medians 4.252380/3.113015/4.700953 Mbit/s for the corresponding
three modes, and 3.970369 for 16-MiB duplex. Native medians are respectively
**14.3%, 32.3%, 7.1% and 26.9% higher**. This is a **historical comparison**,
not a newly rerun/offload-matched controlled baseline. Do not combine it with
that report's raw or separately modified raw-poll1 results.

### Important CPU tradeoff

The fixed 250-us native poller is **not cheap while idle**. A separate roughly
10-second no-application-traffic sample observed:

- Host `mxp/etmx0` kernel thread: **60.29% of one logical CPU**, not 60% of
  the whole host. This uses 6.03 CPU-seconds and host `date` timestamps spanning
  10.001603398 seconds; it is separate from the benchmark's monotonic clock.
- Guest whole one-core CPU: approximately **18.70% busy** by accounted
  delta-busy/delta-total ticks. Those ticks cover 9.52 seconds while uptime
  advances 10.01 seconds; the discrepancy is retained, not silently corrected.
- An earlier, different 43.01-second guest administrative-down window was
  5.45% busy. It is not a controlled matched UP/DOWN or raw/TUN CPU baseline.

There is no benchmark-exact CPU-per-byte or efficiency claim. Idle-polling cost
is a remaining optimization concern; default-off operation creates no native
pump. Three full-MTU ping replies each way averaged about 4.16/4.17 ms in the
initial smoke; that is a tiny latency sample, not a tail-latency characterization.

## Functional and lifecycle evidence

| Check | Bounded result |
|---|---|
| Unarmed firmware with new module and both opt-ins requested | No packet endpoint/netdev; ordinary management/ops and actual SDK code-loading 3/3 passed |
| Native control fd on both endpoints, both cold sessions | Gate63: exclusive open, 16 EBUSY raw-denial cases per endpoint, no raw poll readiness, stable identities across close/reopen |
| Boot A IP | Both-direction ping payloads 1/1472, three replies each; eight UDP/TCP 16-record integrity pairs at small/full sizes |
| Explicit host-server readiness supplement | Four separate UDP/TCP pairs observed ready before dispatching the client; original attempts retained |
| MTU bounds, both endpoints | 68 and 1500 accepted, 67 and 1501 rejected; restored to 1500 |
| Administrative down/up | Three cycles per endpoint; down still drained validated core records into native drops, delivered no echo, preserved session; up restored full-MTU ping |
| Both local fences under finite ping submission | QUIESCE and repeat receipts, host blocking poll wake with ERR/HUP, retained-fd EPIPE/cached diagnostics, rejected terminal link rearm |
| Host packet callback trace, both boots | Positive read/write/order/drain controls, then **0/0 events** in the post-fence terminal/control/link-rearm windows |
| Host removal/lifetime, Boot A | After both fences, 24 retained-fd QUIESCE repeats overlapped a PCI-unbind operation window; netdev removed and retained terminal fd remained safe |
| Fresh cold Boot B | All three identity groups changed; native control, isolated full-MTU two-way ping, UDP/TCP and both-endpoint fencing passed again |

The down tests observed one dropped/drained core record per host cycle and
two per guest cycle. They are **not** ring-saturation or silent-peer tests:
administrative down intentionally continues the kernel transport pump.
Recorded core `tx_full` counters remained zero through the streaming matrix;
that does not prove absence of credit waiting in the native helper.
The software queue's exact depth/expiry and arbitrary fault/AER interleavings
remain outside these physical observations.

Tracing covered only the four host packet callback functions, positively
controlled in each boot. It is not all host/guest MMIO, direct bus observation,
or proof about every subsequent access. The unbind test covers a finite
overlap window, not every possible kernel instruction interleaving.
Already-submitted Linux RX backlog can outlive the local fence.

Guest packet fd6 and namespace fds7/8 were kept distinct. A root-only host
control holder retained the host fd across traffic/fault-sensitive operations;
errors/deadlines did not automatically close, retry, quiesce or reset it.
Both endpoints were explicitly fenced **before** namespace retirement or
approved DM STOP. Host management-only rebind after the Boot-A unbind used
default-off packet mode, not reattachment to the old session.

## Artifacts, tools and reproducibility

Public evidence root:
`/var/lib/shelley/work/mx-packet/native-hw-20261010.Eoapdd/`
(also located by `current-native-hw-run`). Private bootstrap environments,
seed-bearing DTs and private launcher output are excluded from this report.

| Hardware-tested artifact/source | SHA-256 |
|---|---|
| Unchanged portable core | `bee03ef03b71ef0b01448a73f0abda2212ec85a8423667106b19a48815ec0bdc` |
| Shared native helper | `e65a019ef038614b938855ee2898d82aff948e7d2b4ed0ed86f16e9fcd16e455` |
| Installed exact-host module | `d44f202ca9eed9064a738ce4aa814c0b006c4f2222e4af87620cd17adcef7279` |
| Guest Image | `27324b91794be92c3b2b43ad1189ec341798cebd8b74b9e463e7624e2b1cabb1` |
| Booted native-test initramfs | `24ca362e1c91d1c75618f667894a52d0a29dd1dde952e5e99714f58d33bf8590` |
| Former installed module, preserved backup | `a1e16ce5166d8ca1622c631f7ffdd0307536f8696a67f5df5360e86240a6d8f7` |

Original tools and binary hashes are in `deployment-tools.sha256`,
`boot-a/post-test-provenance.log` (remote hashes taken **after** testing),
`base-tools-build-test.log` and `tools/*SHA256SUMS`.
The [native probes](../../src/Maxion/packet/qualification/native/README.md)
are integrated with byte-identical production C/header sources and explicit
offline build/test targets. Relinking from repository paths changes binary
hashes; those new artifacts are not silently substituted for the tested ones.
Both normal and ASan/UBSan integration runs pass **334 checks each**.
No model/mover, seed or automatic service was added to ordinary packaging.

Evidence locators:

- `exact-host-build.*`, `unarmed-native-host.*`: build/warning and unarmed gates.
- `boot-a/native-control-*`, `boot-b/native-control-*`: original native API
  receipts. Boot A host process success was observed by the operator's
  fail-fast SSH invocation; Boot B additionally saves a separate host rc file.
- `boot-a/native-tcp-*-{host.out,host.rc,guest.json,receipt.*}` and corresponding
  pre/post status snapshots: original streaming evidence, not just summaries.
- `boot-a/native-ready-*`, `native-admin-*`, `native-mtu-*`: supplemental
  ready-before-client and administrative checks.
- Each boot's `guest-quiesce.log`, `host-quiesce.out`,
  `host-terminal-trace.out`, `post-fence.trace`, `both-fenced.json`,
  `cleanup-stop.log` and `stopped.json`.
- `boot-a/unbind-quiesce-*`, `host-pci-unbind.*`, `post-unbind-terminal.*`.
- `audit/`: finite independent **offline file audits**, strict negative
  self-tests and recomputed statistics; not independent live operation.
- `final-host-handoff.*`, `final-idle.*`, `final-uart-users.log`,
  `final-guard.log`, `final-unarmed/`, each boot's public
  `private-cleanup.json`: final operator handoff/cleanup.

Initial host-server IP smokes used a two-second wait and retrospective ready
verification; four new strict-before-client pairs close that procedural gap
without changing the original evidence. Host `ethtool` was absent; its failed
read-only observation was retained, then replaced by the reviewed read-only
feature helper. Controller lifetime/validation defects found **offline before
use** were corrected and exercised by 17 offline test groups. The unused
custom namespace mover was not deployed; the shipped BusyBox performed moves.
The finite fence ping's actual packet counts are retained rather than inferred
from argv; intentional post-fence loss is not an integrity trial.

Remaining evidence boundaries include post-run rather than continuous remote
binary hashing, no deterministic source-to-deployed-binary rebuild, and no full
guest feature-name receipt in Boot B. Primary-network equality and private-file
restoration were operator checks under recorded strict scripts. The original
primary-network snapshots also passed independent offline replay; the auditor
did not inspect private bytes or independently observe hardware.

## Final handoff and remaining limits

The parent confirmed both sessions' local fences and STOP before their cleanup.
The last cold boot was capture-only **default-SKIP**, with no arm request.
Firmware boot-status succeeded; actual PCIe SDK code-loading passed **3/3**
with successful process completion. Primary host interfaces, MTUs, addresses
and routes matched the saved baseline; test namespaces, trace instance,
control holders, workloads and UART owners were absent at final checks.

The installed native-capable module is `d44f202…`, source version
`6D21E2F0E560F8667ABBFC4`, with both opt-ins **off**. Its old binary is backed up
under `/root/mxp-native-hw.DXN8p0/pre-native-et-soc1.ko`.
**DKMS source registration was intentionally not changed**; `dkms status`
therefore warns that built and installed modules differ. A future managed
rebuild requires the matching reviewed source and six shared headers, not an
assumption that this one-kernel binary installation updates every package.

Both boots' new seed wrappers/DTBs were removed, and the original staging DTB
was restored byte-identically with mode0600. This is **not secure erasure** of
all historical/RAM copies. Saved qualified baselines remain untouched.

No claim covers IPv6, guest SMP/coherency, concurrent SDK memory allocation
with Linux, arbitrary reset/AER/fault injection, all silicon, indefinite
service, transparent rearm, or silent-peer detection. New raw-mode data
qualification was not substituted for native testing; the earlier raw/TUN
report remains tied to its own artifacts. Keep the opt-in, fresh bootstrap,
exclusive-memory and coordinated fencing/recovery rules.
