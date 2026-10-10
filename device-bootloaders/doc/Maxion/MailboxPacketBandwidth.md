# Maxion mailbox packet bandwidth — verified application goodput

**October 10, 2026 — all 18 bandwidth pairs and three TCP windows accepted.
Final bandwidth-session handoff PASS at 10:58:24 PDT
(`2026-10-10T10:58:24-07:00`, 17:58:24 UTC).**

These are finite, byte-verified **application goodput** measurements, not
maximum mailbox, IP, PCIe or physical-link bandwidth. The sole hardware operator
(parent) performed the authorized trials. This report's author only inspected
public local files and recomputed results offline: no SSH, UART, guard, device,
network or namespace operation, private bootstrap environment or private
directory access.

Current bandwidth evidence root:

`/var/lib/shelley/work/mx-packet/bw-20261010.AvLFro/`

Filenames below are relative to that root unless specified otherwise. This is
a **separate session** from the historical
[hardware qualification](MailboxPacketHardwareQualification.md). That report's
echo soak, cleanup and disabled-state handoff are not bandwidth measurements or
the current session's final state.

## Result status

- **Raw: nine accepted pairs**, three each of host-to-guest (H→G),
  guest-to-host (G→H) and duplex; `raw-suite.rc` is 0.
- **TCP: nine accepted pairs**, three each of H→G, G→H and duplex;
  `tcp-{h2g,g2h,duplex}-suite.rc` are all 0. All three
  `tcpwin-{0,1,2}-accepted-window.json` receipts match their original
  exit/status/bridge evidence. Both bridges in every window exited 0;
  shared-window postchecks passed.
- **Total useful transfer: 96 MiB = 100,663,296 octets**, comprising
  48 MiB raw and 48 MiB TCP. Per transport: six one-way pairs × 4 MiB
  plus three duplex pairs × 8 MiB. Sender and receiver receipts describe
  the same bytes and are not counted twice.
- **Final management/driver/card/UART handoff: PASS**, parent-confirmed at
  the timestamp above and checked against separate public cleanup/reset/
  management/SDK/handoff logs below. This is a historical state at that
  timestamp, not a continuing live-state or ownership assertion.

### Median and observed min–max

Decimal **Mbit/s**, with three trials per transport/mode. Cells contain
**median [minimum–maximum]**; “—” denotes an inactive direction, not missing
traffic. Unidirectional aggregate equals its active direction.

| Transport / mode | H→G useful goodput | G→H useful goodput | Useful aggregate |
|---|---:|---:|---:|
| Raw H→G | 1.451640 [1.451253–1.451699] | — | 1.451640 [1.451253–1.451699] |
| Raw G→H | — | 2.359424 [2.358258–2.360705] | 2.359424 [2.358258–2.360705] |
| Raw duplex | 1.439993 [1.439729–1.442086] | 1.439993 [1.439729–1.442086] | 2.879985 [2.879458–2.884171] |
| TCP H→G | 1.968390 [1.903183–2.041080] | — | 1.968390 [1.903183–2.041080] |
| TCP G→H | — | 2.530565 [2.500125–2.535968] | 2.530565 [2.500125–2.535968] |
| TCP duplex | 1.559222 [1.521979–1.572975] | 1.559222 [1.521979–1.572975] | 3.118444 [3.043959–3.145949] |

Each median is the middle of that mode's **three independently calculated
trial rates**. Min–max describes these samples, not a confidence interval.
There is no pooled raw/TCP result, mixed-direction median or duration-weighted
`sum(bytes)/sum(time)` substituted for the median.

## Method and exact artifact gate

The approved source is
`/var/lib/shelley/work/mx-packet/bandwidth/INDEPENDENT-FINAL-REVIEW.md`.
Its offline software PASS is not itself hardware execution authorization or
hardware performance evidence. Current local source and deployment-binary
hashes were independently rechecked against that gate and
`approved-benchmark.json`:

| Artifact, relative to `mx-packet/bandwidth/` | SHA-256 |
|---|---|
| `mxp-bandwidth.c` | `2c994aac093092ab80b4ff0a5815bcab3bfe70bccaf5f20884aed71e3dc19ec2` |
| `x86_64-static/mxp-bandwidth` | `28e3d4489e7cf0dfe1e198eff5a8863def910e43401d299fc3241458871c9ff1` |
| `riscv64/mxp-bandwidth` | `e83bf87c9f9eca1c14565844b29721d18a2e4a61d1c6df2384c11f959ac946c9` |

The approved test and README hashes also match. Local matching bytes are not a
new independent readback of live deployed executables; staging remains the
parent's responsibility. `benchmark-local-hash-check.log` records the parent's
local gate. Repository source/runbook copies were integrated in commit
`2846f87` under `device-bootloaders/src/Maxion/packet/qualification/`;
both benchmark C files independently match their approved frozen hashes.
See its README and
[packet tools guide](../../src/Maxion/packet/README.md). Rebuilt/relocated
binaries need renewed binary provenance; identical C source is insufficient.

Actual host is always coordinator/client and physical Maxion Linux always
guest/server, including G→H. Each active direction independently streams
**4 MiB = 4,194,304 useful octets**; duplex sends that many each way.
Every mode has three distinct run IDs, in recorded order. This is not an
echo test, and data transfer has no per-packet request/reply handshake.

Both endpoints check every payload byte using a deterministic offset-,
direction- and run-ID-dependent pattern, with exact framing, offsets,
lengths and completion counts. This detects integrity errors; it is not
cryptographic authentication. Each pair must have both exits 0, both
`ok:true`, matching protocol/mode/run/count, exact TX/RX totals,
`verified_rx_bytes == rx_bytes` and `peer_verified_tx_bytes == tx_bytes`.
One failed endpoint or mandatory postcheck invalidates the whole pair.

### Clock and timed interval

The primary denominator is the **actual HOST** receipt's integer
`host_elapsed_ns`, equal to `local_data_done_ns - local_start_ns` on that host:

```text
T_seconds = host_elapsed_ns / 1000000000
direction_bits_per_second = useful_direction_octets * 8 * 1000000000 / host_elapsed_ns
direction_Mbit_per_second = useful_direction_octets * 8000 / host_elapsed_ns
aggregate_Mbit_per_second = (host_tx_octets + host_rx_octets) * 8000 / host_elapsed_ns
```

Host `CLOCK_MONOTONIC` starts **after checked READY, before GO**. It freezes
after its expected useful receive bytes are verified, transmission is fully
submitted and peer DONE/verified-receive count is checked. The timed interval
includes GO/DONE latency, payload generation and verification CPU work,
copies, scheduling, driver work and, for TCP, stack/TUN/bridge work.
UART, process setup, connection establishment and READY startup are excluded.

**ACK/FINAL, raw empty-input/status checks, TCP shutdown/EOF and completion
checks are untimed but mandatory**, under the unchanged overall deadline.
A failure after the frozen timestamp still suppresses successful rates.
`local_completion_ns` exposes the later completion timestamp.

Guest receipt rates are guest-local diagnostics, not an alternative
denominator; guest `host_elapsed_ns` is null. Both duplex directional rates
use the **same host makespan for equal byte counts**, hence their numerical
equality. They are not independently measured maximum steady-state rates;
the aggregate is their sum over that same interval.

`guest-init.log` confirms Linux CPU online `0` and `maxcpus=1`.
The [clock report](ClockValidation.md) distinguishes the calibrated nominal
**9.33 MHz CLINT timebase** from the **1 GHz programmed, unmeasured CPU
frequency**. Current-run `timer-analysis.json` and `sleep10.json` corroborate
timebase/sleep behavior; neither is a CPU-frequency measurement. No guest
timebase scaling is applied to host goodput.

### Numerator and framing limitations

Useful-byte counts exclude the 48-byte benchmark headers, control messages,
mailbox record headers/padding, TCP/IP headers, ACKs and retransmissions.
`framed_*_bytes` counts whole-invocation framing, including untimed controls;
it is **not a timed wire-bandwidth numerator**. Cumulative driver counters
likewise are not per-trial useful-byte counts.

Raw DATA frames contain at most 1500 bytes, **1452 useful bytes** in a full
frame: 2889 DATA frames per active 4-MiB direction. TCP application framing
uses **64 KiB useful bytes**, 64 DATA frames per active direction, handled
with partial stream I/O; these are not 64-KiB wire packets.

Raw deliberately uses **2 ms backpressure pacing** to avoid misleading
minimum-packet POLLOUT spins. This can pace one-way transfers. Different
1452-byte/64-KiB application framing also changes CPU/per-frame cost.
TCP being faster in these samples therefore establishes neither better physical-link
efficiency nor maximum PCIe/mailbox bandwidth. No excluded data warmup was
used; first-trial/cache/process effects and TCP ramp-up may matter.
Three finite 4-MiB samples are not steady-state or saturation proof.

## Raw acceptance and independent recomputation

Inputs are `raw-{0,1,2}-{1,2,3}-{host,guest}.json`,
each `*-host.rc`, original `*-guest.log` exit receipts and `*-start.log`,
plus `raw-accepted-results.json` and `raw-suite.rc`.
The independent calculation did not trust the accepted summary as its input
rate: it recomputed from host integer time and useful counts, then compared
every summary row and both receipts' rounded native-clock rates.

All nine pairs pass count/exit/run/mode/timestamp checks. All 36 raw
pre/post info objects have public v1/192-byte ABI, correct endpoint role,
UP/UP, zero fault reason, valid serialized RX/readiness and nonzero immutable
firmware/host/guest identities. Identities match across endpoints, trials and
pre/post snapshots. Final RX is empty; a host precheck may contain checked
READY. Actual nonce/identity values are not reproduced here.

**Evidence precision:** raw receipt JSON does not serialize `faults`, `flags`,
`tx_free`, `raw_time` or reserved words. The exact approved helper checks those
before successful completion; their per-trial values cannot be independently
read from these JSON objects. Full post-raw namespace preflight statuses
corroborate zero faults, role-exact flags and aligned bounded ring space in
the same session, but are not invented per-trial snapshots.

### All raw trials

Useful-byte columns are actual-host TX (H→G) and RX (G→H); peer receipt counts
match in reverse, with exact receive and peer-transmit verification counts.
Elapsed seconds retain all nine decimal places of the integer-nanosecond
denominator. Rates are rounded to six decimals; exact inputs remain in JSON.

| Mode | Trial / run ID | H→G bytes | G→H bytes | Host elapsed s | H→G Mbit/s | G→H Mbit/s | Aggregate Mbit/s |
|---|---|---:|---:|---:|---:|---:|---:|
| H→G | 1 / 1001 | 4194304 | 0 | 23.121004330 | 1.451253 | 0 | 1.451253 |
| H→G | 2 / 1002 | 4194304 | 0 | 23.114838864 | 1.451640 | 0 | 1.451640 |
| H→G | 3 / 1003 | 4194304 | 0 | 23.113912176 | 1.451699 | 0 | 1.451699 |
| G→H | 1 / 1101 | 0 | 4194304 | 14.228484554 | 0 | 2.358258 | 2.358258 |
| G→H | 2 / 1102 | 0 | 4194304 | 14.213731246 | 0 | 2.360705 | 2.360705 |
| G→H | 3 / 1103 | 0 | 4194304 | 14.221448851 | 0 | 2.359424 | 2.359424 |
| Duplex | 1 / 1201 | 4194304 | 4194304 | 23.306073307 | 1.439729 | 1.439729 | 2.879458 |
| Duplex | 2 / 1202 | 4194304 | 4194304 | 23.301807326 | 1.439993 | 1.439993 | 2.879985 |
| Duplex | 3 / 1203 | 4194304 | 4194304 | 23.267989205 | 1.442086 | 1.442086 | 2.884171 |

## TCP shared-window method and acceptance

The parent uses **three separate 600-second bridge windows**, one per mode,
on its already verified isolated host/guest namespaces. The source programs
are `/var/lib/shelley/work/mx-packet/bandwidth-tcp-window.py` and
`bandwidth-parent.py`; the raw run used the retained
`bandwidth-parent-raw.py`. They were read, never imported or executed by the
offline analyst. Their hashes are retained in the analysis manifest.

Actual per-trial helper deadlines are **150 seconds** and the parent's
actual-host watchdog is **170 seconds**, rather than the guides' illustrative
180-second helper argument. Before every TCP trial, parent code requires
**180 seconds of remaining bridge-window headroom** and a bridge not already
exited. No shortened payload, skipped trial, deadline extension or automatic
retry is part of this method. Headroom is enforced in code; actual remaining
time at each launch is not serialized. Coordinator-local window-start time is
not substituted for the remote actual-host rate denominator.

TCP helper itself performs **no GETINFO**. Healthy same-session packet status
is bracketed by the parent **per mode**, before bridge ownership and after
each endpoint's bridge releases its exclusive packet fd. Thus three trials share a
window bracket; there is no claimed per-trial in-process packet postcheck.
Trial-only PASS is insufficient until that mode's accepted-window receipt
and original bridge exits/post-status evidence pass.

Public preflight and all three windows' configuration logs corroborate pinned host
`net:[4026532857]` and guest `net:[4026532035]`, distinct from their
PID1 namespace; only `lo`/`mxp0`, MTU1500, reciprocal documentation IPv4
peers host `192.0.2.1` / guest `192.0.2.2`, peer-only routes and IPv4 forwarding
off. Host logs also show IPv6 disabled. Helper endpoint is fixed TCP port
40003 on `mxp0`. Offloads/no NAT and the qualified guest's IPv6 absence remain
parent-reviewed topology/bridge prerequisites; this audit did not independently
inspect live firewall state or obtain a new guest IPv6 configuration dump.
CLI namespace confirmation/PID1 inequality alone would not establish isolation.

For every window, original receipts match the accepted-window JSON:

- Both bridge exits 0, both `ok:true`, both pending queues empty.
- Host/guest bridge packet and TUN counts match in both directions.
  These include network protocol traffic, not useful counts.
- Packet status deltas match bridge counts. Host/guest pre/post snapshots are
  healthy, empty, and retain the same identities as the raw trials.
- Pre-retirement TCP drain logs contain no active connection/listener
  (only permitted TIME_WAIT entries, if any).

| Accepted window / mode | Trial run IDs | Host packet TX | Host packet RX | Host bridge elapsed s | Guest bridge elapsed s |
|---|---|---:|---:|---:|---:|
| 0 / H→G | 2001–2003 | 8718 | 6041 | 81.479382648 | 76.712516193 |
| 1 / G→H | 2101–2103 | 4371 | 8718 | 70.362403343 | 65.550427124 |
| 2 / Duplex | 2201–2203 | 11210 | 12445 | 95.268627078 | 90.484972356 |

Bridge elapsed values are diagnostic lifetimes, not bandwidth denominators.
All host/guest pre/post identities match the raw session and one another.

### All TCP trials

Inputs are `tcp-{0,1,2}-{1,2,3}-{host,guest}.json`, each host exit receipt,
original guest/start logs, `tcp-accepted-results.json`, three suite exits and
all three accepted windows with their original pre/post/topology/bridge logs.
Every pair independently passes the same exact byte, exit, mode, run, framing
and host-clock formula checks as raw. Each active receiver verifies exactly
4194304 octets, matched by its sender's peer-verified TX count; inactive
direction counts are zero. Both endpoint exits are 0 for all nine pairs.

| Mode | Trial / run ID | H→G bytes | G→H bytes | Host elapsed s | H→G Mbit/s | G→H Mbit/s | Aggregate Mbit/s |
|---|---|---:|---:|---:|---:|---:|---:|
| H→G | 1 / 2001 | 4194304 | 0 | 16.439550718 | 2.041080 | 0 | 2.041080 |
| H→G | 2 / 2002 | 4194304 | 0 | 17.630694501 | 1.903183 | 0 | 1.903183 |
| H→G | 3 / 2003 | 4194304 | 0 | 17.046636102 | 1.968390 | 0 | 1.968390 |
| G→H | 1 / 2101 | 0 | 4194304 | 13.421100999 | 0 | 2.500125 | 2.500125 |
| G→H | 2 / 2102 | 0 | 4194304 | 13.259661674 | 0 | 2.530565 | 2.530565 |
| G→H | 3 / 2103 | 0 | 4194304 | 13.231407787 | 0 | 2.535968 | 2.535968 |
| Duplex | 1 / 2201 | 4194304 | 4194304 | 22.046573773 | 1.521979 | 1.521979 | 3.043959 |
| Duplex | 2 / 2202 | 4194304 | 4194304 | 21.331834338 | 1.572975 | 1.572975 | 3.145949 |
| Duplex | 3 / 2203 | 4194304 | 4194304 | 21.519983325 | 1.559222 | 1.559222 | 3.118444 |

## Cleanup and final handoff — PASS

The parent confirmed the final safe bandwidth-session handoff at
**10:58:24 PDT on October 10, 2026**
(`2026-10-10T10:58:24-07:00`). These later receipts are separate from the
timed data and do not change any bandwidth denominator. Their author remained
the sole hardware operator; this report checked only the saved public logs.

| Cleanup / recovery gate | Public evidence and observed result |
|---|---|
| Guest namespace retirement | `guest-netns-cleanup.log`: only `lo` remains; keeper PID 109/start 116309 fenced before owned TERM; TERM command exit 0, keeper exit 143; namespace FD8 closed; packet status still UP/UP, zero faults. Exit 143 is the intended keeper termination, not a failed bandwidth peer. |
| Host namespace retirement | `host-netns-cleanup.log`: parent reports primary interfaces/MTUs/addresses/routes unchanged and test namespace removed; packet status remains UP/UP, zero faults and the same session identities. |
| Both local quiesces | `bandwidth-quiesce-{guest,host}.log`: guest quiesce exit 0, local state 4, zero faults; retained host fd fenced, host local/peer states 4/4, zero faults; repeated host quiesce receipt identical. |
| Stop after armed session | `stop-and-driver-log.log`: DM STOP status 0, latency 801 µs, core bits `0000`; subsequent status 0. |
| Fresh unarmed reset / host-up | `final-reset.log`, `final-unarmed/sp.log`, `final-host-up-stop.log`: SOC reset, retained firmware `e9495ec`, DEFAULT SKIP with no candidate/PC-MX/TRNG access, then SP ready; default-off host-up exposes management/operations nodes, no packet endpoint; cold-stub STOP status 0, latency 110 µs, core bits `0000`, subsequent status 0. |
| Management and actual PCIe SDK | `final-health-sdk.log`: Firmware Boot Status **Success**; actual PCIE device-layer code-loading tests **3/3 PASSED**, 603 ms total, process exit 0. Parent confirms the same pinned test images as the qualification run. |
| Final host / UART handoff | `final-handoff.log`: exact timestamp, packet feature `N`, cores held, final fresh ET dmesg excerpt without errors, `FINAL_HOST_SAFE`; `final-local-handoff.log`: operator PASS for UARTs free, Maxion stopped, feature off, namespaces removed and healthy management/SDK. |

The consolidated operator handoff confirms namespace absence, no device users,
empty Docker state and **all four UARTs free**. Those are parent checks recorded
in the public PASS receipts, not new live inspections by this analyst.
Earlier `stop-and-driver-log.log` includes unknown-DIR warnings. The unarmed
ROM capture includes an initial SPI boot failure followed by successful PCIe
boot, and VMIN/DVFS warnings; the later SP-ready/management/SDK receipts
establish the final recovery. “Final dmesg without errors” does not claim every
historical boot or driver log line was warning-free.

**Retained disabled, not rolled back:** experimental BL2 `e9495ec` remains
installed with default packet SKIP, and the new host driver
`37b92aa76166442a153bfb33eefa1d0486d4ebc52c03efb63077e8834b522565`
remains installed with packet feature default-off. The final state is neither
an armed guest session nor restoration of the old firmware/driver binaries.

The parent reports deleting the fresh bandwidth seed wrapper and DTB copies
from both staging sides, and restoring the pre-bandwidth staging DTB with mode
0600. No private files were inspected or reproduced, and **no secure-erasure
claim** is made. This completed bounded development measurement does not
authorize rearming, another hardware run or a production-readiness claim.

## Reproduce the offline analysis

New public artifacts are under `offline-bandwidth-analysis/`:

- `analyze.py`: whitelist-based public-file reading and statistics only;
  no subprocess, network, device, namespace or private-file access.
- `analysis.json`: independently checked exact integer times/counts, all
  reviewed trials, medians/ranges, completion overhead, window checks and
  SHA-256 evidence manifest, including the later public handoff logs.
  Identity fingerprints, not nonce values, are reproduced. The completed
  snapshot covers all 18 pairs, three windows and final handoff.
  The conservative script default still audits only raw plus TCP window 0;
  explicitly select all three windows to reproduce this completed snapshot.

```sh
python3 /var/lib/shelley/work/mx-packet/bw-20261010.AvLFro/offline-bandwidth-analysis/analyze.py --tcp-groups 0,1,2 --final-handoff
```

This snapshot passed **1691 assertions** across all 18 reviewed pairs and
the public final handoff evidence.
The script rehashes inputs at the end to reject a changing snapshot. The
full-window option requires exactly nine TCP summary rows, three accepted
mode windows, all suite/endpoint exits and exactly 96 MiB useful bytes.
`--final-handoff` additionally checks the listed public cleanup/recovery
receipts and records the parent-confirmed handoff, without accessing private
files or operating hardware. Neither option provides hardware execution
authorization or a continuing live-state attestation.
