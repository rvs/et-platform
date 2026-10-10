# Maxion mailbox performance and integrity qualification

**October 10, 2026 — completed on one card with one Linux CPU.**
The final hardware handoff was **13:52:56 PDT
(`2026-10-10T13:52:56-07:00`)**: Maxion stopped, cold boot unarmed/default-SKIP,
packet mode `N`, no packet endpoint, and real PCIe SDK code-loading **3/3 PASS**.

This is measured, finite **application goodput**, not PCIe bandwidth,
a guaranteed sustained rate, or production/SMP certification. The parent alone
operated the hardware. Offline reviewers inspected source and public receipts;
their software/model results are distinguished from physical traffic below.
The user explicitly granted assumed exclusive ownership for this session.

Evidence root, outside the repository:

`/var/lib/shelley/work/mx-packet/perf-20261010.BIfEjW/`

The earlier [functional qualification](MailboxPacketHardwareQualification.md)
and [first bandwidth run](MailboxPacketBandwidth.md) remain historical evidence.
Comparisons here use a **fresh baseline in this performance session**, not
selected numbers from the earlier run.

## Result and selected setting

For the qualified drivers and single-core configuration, add
**`--active-poll-us 250` to both `mxp-tun` invocations**, inside the already
verified isolated namespaces described in the
[packet tools guide](../../src/Maxion/packet/README.md).
Keep MTU1500, `IFF_TUN|IFF_NO_PI`, no offloads, documentation-only peer addresses,
no uplink/NAT/default route, and finite bridge lifetimes.
The option does not create addresses/routes or authorize deployment.

**The default remains `--active-poll-us 0`**, preserving original legacy
pacing. A standalone attempt to remove the readable-event sleep regressed
performance with the old drivers; that default was rejected, not hidden.

### TCP: fresh baseline versus selected 250-us mode

Decimal **Mbit/s**; median **[observed minimum–maximum]**, three trials per
mode, **4 MiB per active direction**. Duplex is aggregate useful bytes divided
by the common host makespan, not the sum of separately measured one-way peaks.

| Mode | Fresh baseline | New drivers + 250-us bridge | Median change |
|---|---:|---:|---:|
| Host → guest | 2.043197 [2.031195–2.173452] | 4.252380 [4.244535–4.257184] | +108.1% |
| Guest → host | 2.498174 [2.445930–2.585125] | 3.113015 [3.112497–3.114716] | +24.6% |
| Duplex aggregate | 3.220190 [3.018143–3.221030] | 4.700953 [4.624663–4.826923] | +46.0% |

Longer transfers matter: three **16-MiB-per-direction** TCP duplex pairs
measured **3.970369 [3.741141–4.024886] Mbit/s aggregate**, below the 4-MiB
median. Neither sample size establishes a sustained maximum. Do not pool
different sizes, directions, boots or load conditions.

### Raw: unchanged benchmark, then a separately labeled pacing experiment

The canonical benchmark is unchanged. It uses 2-ms TX-backpressure waits and
up to 50-ms RX/control waits, which can leave receive progress dependent on
periodic worker notifications even with demand RX.

| Mode | Fresh baseline | New drivers, canonical benchmark | Median change |
|---|---:|---:|---:|
| Host → guest | 1.451583 [1.451265–1.451696] | 1.451522 [1.451205–1.451663] | essentially unchanged |
| Guest → host | 2.369968 [2.363369–2.371529] | 3.212466 [3.211572–3.223405] | +35.5% |
| Duplex aggregate | 2.882616 [2.877186–2.886853] | 5.143825 [5.138492–5.164768] | +78.4% |

A separately built, independently reviewed **raw-poll1** derivative changes
exactly one line in `qualification/mxp-bandwidth.c:162`:

```diff
-    int ms = throttle ? 2 : 50;
+    int ms = b->raw ? 1 : 50;
```

Poll masks, positive blocking waits, goals, framing, byte verification, timing,
identities, error handling and mandatory postchecks are unchanged; TCP behavior
is unchanged. The repository's canonical benchmark remains frozen.

| Raw-poll1 mode | Median [minimum–maximum], Mbit/s |
|---|---:|
| Host → guest | 3.990117 [3.754621–4.060884] |
| Guest → host | 3.502763 [3.502717–3.520825] |
| Duplex aggregate | 5.367819 [5.335525–5.459052] |

These gains include **changed benchmark RX/TX pacing interacting with the
driver**, not solely a driver optimization. Three longer raw-poll1 duplex
pairs, 16 MiB each direction, measured
**5.328393 [5.297864–5.360798] Mbit/s aggregate**.

## What changed — and what did not

| Commit | Change |
|---|---|
| `857b6cc` | Immutable 256-entry CRC32C table replaces the bit-at-a-time recurrence; independent differential/corruption tests added. |
| `9cfead6` | Initial readable-event sleep removal and deterministic bridge tests; hardware regression retained as evidence. |
| `ad1ded9` | Read/poll may receive **one** pending record into an empty local FIFO after fresh successful validation. |
| `912dc27` | Restores original default bridge pacing; adds bounded, explicit active polling and expanded tests. |

CRC polynomial, initial/final XOR, serialized coverage, logical-zero CRC field,
padding checks and on-wire format are identical. The shared core is
byte-identical outside `mxp_crc_byte`. **No metadata, generation, sequence,
CRC, header or padding validation was removed.** Every 32-bit MMIO access,
ordering barrier and completion readback remains.

Demand RX treats the initial hint only as permission to attempt one receive:
the unchanged core freshly validates again. It retains the same MMIO mutex,
copy-before-credit publication and post-usercopy validation. User copies stay
outside MMIO serialization; short/EFAULT reads and close/reopen retain packets.
Guest `AGAIN` now prevents delivery/dequeue from an unstable snapshot.
An independent reviewer found a transient self-waking poll loop in the first
candidate. It was corrected and regression-tested **before hardware deployment**:
failed transient demand attempts do not manufacture wakes/progress.
Both periodic worker bodies, their eight-slot limits and shutdown/cancellation
paths remain unchanged.

Enabled bridge polling uses a positive high-resolution `ppoll` timeout during
a **20-ms recent-useful-progress window**, then returns to a 10-ms idle wait.
Only packet admission or successful forwarding renews that window. False
readable/writable hints yield with bounded sleeps; enabled waits respect the
remaining duration. Queues remain eight packets per direction. Requested wait
values are not hard-real-time scheduling guarantees.

There is no new wire/UAPI, DMA, IRQ, cached-DDR sharing, larger SRAM allocation,
SCP pool, native netdev, relaxed MMIO, or lost-packet allowance.
These larger changes remain separate design/qualification work.

## Experiments retained, including regressions

TCP medians below use the same canonical benchmark, three 4-MiB trials/mode.
Columns are one-way H→G, one-way G→H and duplex aggregate Mbit/s.

| Configuration | H→G | G→H | Duplex |
|---|---:|---:|---:|
| Fresh original baseline | 2.043197 | 2.498174 | 3.220190 |
| Original drivers, RX-sleep removal only — rejected default | 1.446938 | 2.590743 | 2.714327 |
| CRC-only drivers, original bridge | 1.984543 | 2.502528 | 3.038437 |
| CRC + demand RX, original bridge pacing | 2.294056 | 3.042351 | 4.054842 |
| New drivers, active1000 us | 3.705496 | 3.009371 | 4.587237 |
| New drivers, active250 us — selected opt-in | 4.252380 | 3.113015 | 4.700953 |
| New drivers, active100 us | 4.246311 | 3.154183 | 4.445745 |

Shorter waits were not uniformly faster. Selection of250 us is a practical
choice within these samples, not proof of a universal optimum.
CPU usage, packet timing and credit-return timing matter; changing the requested
2-ms delayed-work constant to1 ms would still produce one jiffy at HZ250.

Separate diagnostics:

- A bounded host trace of a verified256-KiB transfer captured **2299/2299**
  events without reported drops/overruns. Across185 matched worker callbacks,
  median callback **wall** time was1.096 ms and median start gap8.000 ms.
  Wall time includes locking/scheduling/tracing; it is not an isolated MMIO
  transaction-latency or CPU measurement.
- On Maxion, three pure-RAM CRC invocations of10000 records ×1532 bytes each
  had median641.587352 ms for the original implementation and156.713076 ms for
  the table, approximately **4.094×** faster, with identical independently
  checked accumulated result1452217685. This did **not** imply a4× link gain.
- Guest `/proc/stat` snapshots bracket whole trial orchestration, not just its
  timed data interval. They are coarse diagnostics, not per-process CPU costs
  or proof of a CPU/idle-power bound. The calibrated9.33 MHz is the CLINT timer,
  **not CPU frequency**.

## Integrity and lifecycle qualification

**107 successful streaming pairs verified 780,140,544 useful octets
(744 MiB)**. Host TX+RX counts each transferred direction once; mirrored peer
receipts are not counted again. This excludes the trace pair, functional echo,
IP smoke, file-staging traffic and CPU-only model memory operations.

- Eleven three-mode, three-trial4-MiB matrices:528 MiB. These include the rejected
  bridge candidate and the separately labeled raw-poll1 experiment.
- Three raw-poll1 plus three TCP duplex pairs at16 MiB/direction:192 MiB.
- Release-package TCP duplex under competing guest CPU-only model work:
  8 MiB/direction, one pair,16 MiB; aggregate3.912723 Mbit/s.
- Release-package TCP duplex without that load:
  4 MiB/direction, one pair,8 MiB; aggregate4.810567 Mbit/s.

All included pairs require both process exits0, both successful receipts, exact
TX/RX/verified/peer-verified counts, matching run identity and mandatory
completion checks. **No payload corruption or transport fault was observed in
these accepted traffic checks.** This is not a claim that finite testing proves
all possible corruption, crashes or silicon interleavings impossible.

Additional physical endpoint/network checks:

- Frozen API gate31 passed on **both** architectures: bounds, exclusive open,
  short-read/EFAULT and reopen retention.
- Three sweeps of every length1..1500 per direction: **4500 checked packets
  per client**, plus512×1500-byte burst/window64/stall200-ms tests each way,
  requiring observed backpressure and healthy unchanged-session postchecks.
- A real partial-usercopy test on **both architectures in two boots** observed
  13 accessible bytes modified before EFAULT. Ordinary close/reopen retained
  the complete1500-byte frame; the full retry matched every byte without
  duplicate RX accounting.
- Both-direction ICMP payload1/1472, UDP16×1/1472 and TCP16×1/1460 passed in
  verified isolated namespaces on the packaged release.
- Both endpoints passed synchronous QUIESCE with the host fd acquired and
  retained **before** guest quiesce. Retained fds returned EPIPE for reads and
  writes, exactly ERR|HUP for poll, and five stable cached GET_INFO snapshots
  except allowed guest CSR_TIME changes. In two shutdown windows the filtered
  host packet read/write/order/drain trace recorded **0/0 events after fencing**.
  This is bounded host instrumentation, not direct observation of every bus
  master or a new guest-bus trace.

Software coverage, distinct from mailbox traffic:

- Full native and ASan/UBSan suites: **17,794,112** independent CRC comparisons,
  lengths/alignment/bounds,1664 representative record-bit fault injections,
  **1,344,000** cursor/length/direction cases,5018 handshake schedules,
  60000 randomized FIFO operations and40000 threaded model frames.
- Actual-source host/guest frontend tests cover demand receive, registered-poll
  transient self-wake regressions, true partial-copy failure, stalled-copy
  shutdown, revocation/removal and forbidden post-fence MMIO. Host suite:
  2319 checks; native/sanitizer and single-CPU repetitions passed.
- 139 deterministic bridge cases,53 exact original/default controls, parser,
  false-readiness, window/deadline and signal regressions passed; independent
  fortified and additional boundary checks passed.
- The **full CRC/core/threaded suites also executed successfully on Maxion**,
  in ordinary test RAM, including all1,344,000 cases and40000 threaded frames.
  Their476.09-second run stayed within its original600-second timeout; real
  duplex TCP also completed while that CPU workload was active. These model
  operations do not establish physical mailbox atomicity or ordering.
- Discovery/firmware lifecycle models, DTS and optional-initramfs packaging
  regressions passed. The released archive was subsequently actually booted:
  of19 entries, only `usr/bin/mxp-tun` contents differ from the saved archive;
  init, BusyBox, modes/owners/device numbers and no-autostart behavior remain.

### Preserved investigation and orchestration exceptions

The rejected sleep optimization and pre-deployment self-wake bug are above.
The original model observer exhausted65 polling attempts before the unchanged
guest timeout; its exit1 is retained. The **same execution**, not a rerun, was
observed successful within the original external650-second bound.
An IP receipt parser counted a server-ready JSON event as a second result;
the already successful original pair was validated, then only the seven
unattempted pairs ran in the same unextended bridge window.
Three offline-only executables were briefly copied into private host scratch
by a wildcard; they were **never executed** and were explicitly removed before
helper qualification. Guest helper deployment contained only the intended
production helpers. The first final capture invocation rejected inconsistent
duration arguments **before opening ports or issuing reset**; corrected
capture-only arguments preceded the single final reset.
These records remain in the evidence; none is silently rewritten as a clean
original orchestration exit or omitted from an alleged all-attempts-success claim.

## Reproduction and provenance

Use the existing [build/bootstrap/lifecycle procedure](../../src/Maxion/linux/PacketDriver.md)
and [tool/network procedure](../../src/Maxion/packet/README.md), with fresh
one-boot firmware arming and fresh private bootstrap material. Do not reuse a
qualified boot's seed/DTB, skip quiesce ordering, run SDK workloads with Linux,
or treat file close as shutdown.

Offline targets remain:

```sh
make -C et-common-libs/tests/mxpacket test sanitize
make -C device-bootloaders/src/Maxion/packet all test test-sanitize
make -C device-bootloaders/src/Maxion/packet qualification-test qualification-test-sanitize
et-driver/tests/test-packet-host.sh /an/explicit/offline/output
device-bootloaders/src/Maxion/linux/test-packet-frontend.sh
```

These commands do not deploy or access hardware. Use explicit output paths to
preserve saved comparison artifacts. The bridge option is manual and opt-in;
no daemon, route, SSH server or automatic TUN startup was added.

| Artifact | SHA-256 |
|---|---|
| Shared core | `bee03ef03b71ef0b01448a73f0abda2212ec85a8423667106b19a48815ec0bdc` |
| Host frontend | `85ea7d89d532742b9d4fd449275d80761a85dc5b774f5d87db2ef37b156a71e6` |
| Guest frontend | `a2aa6be1cf025c65458920aa2735922fdd1989871b8531e679d007c94f9e5a27` |
| Installed host module | `a1e16ce5166d8ca1622c631f7ffdd0307536f8696a67f5df5360e86240a6d8f7` |
| Tested guest Image | `8affd124cd828e6a09c32121c7acdf2ff91251784b61d13c3fae42631f97ca3a` |
| Booted release initramfs | `22552a24cf4b989bf066a96a1eb93e9e072f609abb2ea538c36aa65ca652eefc` |
| Static host adaptive bridge | `99943893df54c0ab4894696e6572cdff9271338c5209dce11da5e6f65da0a0d5` |
| Packaged/executed guest adaptive bridge | `ed0f756d3d48c1bb48afe71d841676709ccde5fbf39cd27958cfd7d3c2a8068e` |
| Canonical benchmark source | `2c994aac093092ab80b4ff0a5815bcab3bfe70bccaf5f20884aed71e3dc19ec2` |
| Separate raw-poll1 source | `7d5b4d8b8284d7b906810597e2503ba55239ddb478544e68be22caa5aeb0ea0f` |

The actual host kernel is5.15.140-release-94a7f6a-81353a4; guest is the pinned
Linux6.12.112-etsoc1-maxion, `maxcpus=1`, calibrated9330000-Hz DT. Both use HZ250.
Source snapshots and build logs are under `crc-source`, `final-source`,
`build-*-*.log`/`build-*.log`; release artifacts are under
`final-linux-build/arch/riscv/boot/Image`, `final-et-soc1.ko` and `release/`.
The baseline sources/artifacts were retained separately.

Original per-pair/window receipts live in `baseline`, `bridge-only`, `crc-only`,
`final`, `adaptive-{1000,250,100}`, `final-raw-poll1-pacing`,
`soak-{raw,tcp}-16m-duplex`, `release-boot` and `release-ip`.
`offline-analysis/` recomputes public measurements and scoped qualification
gates; its generic measurement summary deliberately does not itself certify
a whole-project hardware handoff. `parent-streaming-totals.json` independently
recounts both endpoints' original107 pairs. Source/helper review reports,
negative controls and fixed-code evidence are retained outside the repository.

## Final handoff and limits

Original handoff evidence: `release-ip/perf-release-*`,
`release-ip/{guest,host}-netns-cleanup.log`, `release-ip/fenced-stop.log`,
`install-tested-module.log`, `final-reset.log`, `final-unarmed/`,
`final-host-up-stop.log`, `final-health-sdk.log`, `final-handoff.log`,
`final-uart-users.log` and public `private-cleanup.json`.

The parent confirmed the timestamped handoff stated above: both local fences,
STOP, approved PMIC `rsoc` **without arming**, host-up, default-off packet
feature/no endpoint, all Maxion cores stopped, successful management boot status
and actual PCIe code-loading3/3 with process exit0. Test namespaces/trace instance
were removed, primary networking unchanged, and no device/UART/SDK owner left.
The tested host module is installed for the current kernel, source version
`01841D1644E5631BA70FBBB`; the prior `37b92…` module is backed up.
**DKMS source registration was not changed**: a future managed rebuild requires
the corresponding reviewed sources/headers, not an assumption that this binary
installation updates every kernel/package.

Four boots' new seed wrappers/DTBs were removed privately: eight local files and
four host wrappers; the original pre-performance staging DTB was restored
identically with mode0600. No seed contents are part of this report, and this is
**not a secure-erasure claim**. Firmware was not reflashed during performance
work; the previously qualified experimental firmware remains default-SKIP.

The result is a faster, tested **single-card, single-core development link**.
It does not qualify SMP/cache coherency, concurrent SDK memory allocation with
Linux, arbitrary reset/removal interleavings, security against malicious peers,
all silicon revisions, or indefinite service. Keep every correctness check and
the established ownership/bootstrap/fencing procedure; further reduction of
MMIO validation or architectural changes needs its own review and evidence.
