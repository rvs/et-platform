# Maxion mailbox packet hardware qualification — bounded development link

**October 10, 2026; branch `maxion`; qualification-phase handoff completed
at 10:13:20 PDT (`2026-10-10T10:13:20-07:00`).**
This records the sole hardware operator's (parent's) authorized run on one
ET-SoC-1 card at esperanto-soc5, PCI `0000:01:00.0`. Public local evidence:

`/var/lib/shelley/work/mx-packet/hw-20261010.AkGbdi/`

Filenames below are relative to that root unless stated otherwise. This report
uses the public logs and parent-provided results only. Its author performed no
SSH/UART/guard/hardware operation and inspected no private bootstrap environment
or seed-bearing directory. No private RTL contents, secret seed, actual nonce
value or replayable saved arming request is reproduced here.

## Decision and scope

**PASS within tested bounds:** a polling, CPU-copy, single-Linux-CPU raw packet
link and an explicitly activated, isolated point-to-point IPv4 TUN link. Both
fresh armed boots exchanged all payload lengths 1–1500 and passed bounded
pressure; boot2 passed real API checks and ping/UDP/TCP integrity checks.
The final 10,000 x 1500-byte echo soak passed on both endpoints, followed by
post-traffic management health, both local quiesces and DM STOP.

**Qualification-phase handoff PASS as of 10:13:20 PDT on October 10, 2026:**
unarmed default-SKIP boot, host-up, STOP, feature-off/no endpoint, management
boot status, actual PCIe SDK smoke and UART/card cleanup were confirmed.
Experimental firmware and the new driver were retained disabled, **not rolled
back**. This is a historical state at that timestamp, not a continuing ownership
or live-state assertion. Any later rearming/bandwidth measurement is a separate
session and is not evidence or a result claimed in this report.

This is not formal ordering/atomicity proof, a measured six-region capacity
claim, all-card qualification, SMP safety, transparent restart, SDK coexistence,
production readiness, line-rate throughput or a full closure of the
[implementation plan](MailboxPacketImplementationPlan.md). Standalone
word-pattern/adjacent-word diagnostics and the broad restart/fault matrix remain
separate gates; successful packet traffic does not substitute for them.

## Compatibility order and recovery boundary

1. The parent obtained authorization to TERM the earlier `picocom` owner and
   used the approved reset/host-up sequence. The initial management query failed
   (`current-firmware-identity.log`); it is not a successful identity receipt.
   After recovery, the baseline was production BL2 `89e1b4f`, Minions 0.25.1 and
   PMIC 1.6.1. Later successful revision queries, not that initial failure,
   establish this baseline.
2. The new host module was installed on that legacy firmware **before** packet
   firmware activation. Default-off retained the management/operations nodes.
   Explicit `mx_packet=1` also retained management, logged capability absent
   and exposed no packet node. This is the intended negative compatibility PASS,
   not a working link on legacy firmware.
3. The parent deployed only the validated SP_BL2 replacement in the production
   flash base, using production OTA mode 5. Raw OTA traces report all loaded
   bytes verified and identify the PMIC image as unchanged 1.6.1, so its update
   was skipped. This does not mean arbitrary flash contents were read back.
4. An **unarmed** experimental boot passed boot-status/host-up and DM STOP
   before the first armed candidate access. The ordinary default-SKIP path
   therefore had real-board recovery evidence before probing.
5. Two separate cold boots were armed once each with fresh operator identities.
   The one-boot interlock was disabled after each confirmation. The second
   public console controller was later interrupted after arming; that capture
   interruption is not a failed boot or an additional arming attempt.

Evidence: `driver-new-legacy-fw.log`, `driver-legacy-negative-test.log`,
`production-base.manifest`, `pmic-version.log`, `ota-raw.log`,
`unarmed-first-{host-up,boot-status,maxion-stop}.log`,
`armed-{first,second}-console.log`, `host-enable-{first,second}.log`.

This operator interlock is not authentication or a hard MMIO-hang timeout.
Never replay captured nonces/challenges or use an old public receipt as a
bootstrap input. Every attempt requires fresh live state, independent private
host-CSPRNG entropy and one-use private DT outputs. Reset, abort or ownership
change invalidates them. No PMIC-off/JTAG fallback or automatic retry is assumed.

## Artifact and flash preservation record

| Artifact | Size / revision | SHA-256 |
|---|---|---|
| `production-base.bin` | 4,194,304 bytes; production BL2 `89e1b4f` | `465257c43015f891800dc7925ef8bb40de2c0b6076a8105d48d85bb2c48d9d20` |
| `sp_bl2_packet.img` | **438,044 bytes**; header git `e9495ec` | `42acc4b0e9abf39ca9c520d87175996ceb91e278baaf8e0d7bd1d9eecec4b936` |
| `flash-packet.bin` | 4,194,304 bytes; both SP_BL2 slots replaced | `e39e47fc8aaa493e7886dfb762fe4b5d1d159c82be26e128ef1255b0655e2703` |
| `../host-native/et-soc1.ko` | actual host 5.15 build; deployed new module | `37b92aa76166442a153bfb33eefa1d0486d4ebc52c03efb63077e8834b522565` |
| `../guest/out/Image` | retained Linux 6.12.112 build | `ecdd0b1a256c7fa1ee77bbb1e1f7dcbca4fa04a9267fb8b45f0c9a84cdae12a2` |
| `../guest/out/initramfs-packet.cpio` | retained packet-tools initramfs | `6d47801b1d03ebb764243b2e1f665fa90ee18289babed39f1fece058cab9d47c` |

`image-check-production-reference.log` validates EEFH type 2, body 434,816,
two regions, entry `0x40400000`, body hash, unsigned certificate consistent with
the baseline, and fit within the **479,216-byte SP_BL2 reservation**.
The padded raw CMake binary was not substituted for this image.

`flash-preservation-proof.txt` and independent
`pre-ota-offline-recheck.txt` establish that both partition tables and **every
byte outside both SP_BL2 reservations** are unchanged from the production base:
PMIC, BL1, PCIe configuration, Minion images, training/config data and existing
counters outside those reservations were not repackaged. OTA subsequently
updated its normal priority counters; input-file preservation is not a promise
that those live bookkeeping bytes never change. BL2 retains the production
attempted/completed boot-counter fixes in source revision `e9495ec`.

`../guest/out/SHA256SUMS` is the retained build manifest, not an attestation of
every staged byte by the live Linux console. Fresh private bootstrap DTs are
deliberately absent. Boot1 used the old 3,733,333-Hz timebase; boot2 used a fresh
private DT with 9,330,000 Hz, subsequently canonical in `57ba7a8`. Static
unattested build DTBs are not approved boot handoffs.

## Physical mapping and boot observations

The parent reports PASS from the armed-first/armed-second SP captures for:

- Cold-disabled **iATU4 independence**, without adopting a retained mapping.
- Pre-release full-page/parity initialization, then mapping/discovery.
- Preservation of the existing iATU 0–3 values.
- PC-MX `0x30001000`, size 4096, exposed through unchanged BAR0 offset
  `0x7fffff000`: actual host page **`0x4ffffff000`**.
- CRC-covered appended discovery: original DIR 352 plus descriptor 64 =
  **416 bytes**, inside the 512-byte reservation.

These are the operator's physical results, distinct from the mocked firmware
assertions in [the status report](MailboxPacketStatus.md). Historical controller
configuration describing six regions is provenance, not a six-region silicon
measurement. Candidate 4 working independently on this board does not establish
capacity or ownership on another board.

Both boots reached Linux 6.12.112 and BusyBox 1.37.0; CSPRNG initialization was
logged. `/sys/devices/system/cpu/online` returned **`0`**, and the actual
command line retained `maxcpus=1 random.trust_bootloader=on`. Both drivers were
UP/UP with fault_reason 0 and faults 0. The kernel's SMP build banner and OpenSBI's
four-hart inventory do **not** mean four Linux CPUs were qualified: secondary
harts remain under OpenSBI ownership, not necessarily in reset.

Evidence: `boot1-guest-start-sweep.log`, `boot2-guest-init.log`,
`boot{1,2}-console-summary.log`, public receipts and host status snapshots.
Firmware/host/guest identities differed across the cold boots without printing
their values here. Each boot used a fresh live-OFFER producer, not cached JSON,
manual PAGE_READY, a weakened RNG gate or a reused DT seed.

## Raw packet and API evidence

| Check | Boot1 | Boot2 | Public evidence |
|---|---|---|---|
| Every length 1–1500, host client and guest client separately | PASS | PASS | `boot1-{sweep,reverse-sweep}*`; `boot2-{forward-sweep,reverse-sweep}*` |
| Burst 256 x 1500, window 64, finite RX stall and required TX pressure, each client direction | PASS | PASS | `boot1-{burst,reverse-burst}*`; `boot2-{forward-burst,reverse-burst}*` |
| Host short receive, retained queued packet and client reopen | PASS | Repeated by API gate | `boot1-short-host.json`; `boot2-api-host.json` |
| Actual x86-64 and RV64 API gates, opposite one-packet echo | Not the full gate | PASS both | `boot2-api-{host,guest}.json`, peer echo receipts/logs |
| Final 10,000 x 1500 echo, 10,000 each way | Not run | PASS, both exit 0 | `boot2-soak-host.{json,rc,stderr}`, `boot2-soak-guest.log` |

Sweep clients checked 1,500 replies and 1,125,750 payload bytes each way per
sweep; burst clients checked 256 replies and 384,000 bytes each way per burst.
The echo server's `checked:0` is expected: **the client** performs the byte-for-byte
check. Guest-client receipts, not host echo `ok:true` alone, establish reverse
integrity. TX EAGAIN was observed in both pressure directions; it is endpoint
backpressure, not proof that only the physical ring was full. Variable-size wrap
traffic is not the exhaustive aligned-position test performed offline.

The final host burst client reported `ok:true`, `checked:10000`, TX/RX 10,000
packets and TX/RX 15,000,000 bytes, exit 0; elapsed 101,519,035,580 ns.
Its stderr reports **19,984 TX EAGAIN** events (distinct from the JSON's 46,312
combined EAGAIN events). The guest echo reported `ok:true`, exit 0, matching
TX/RX packet/byte totals and elapsed 103,710,214,266 ns. Guest echo `checked:0`
remains expected; the host checked all 10,000 complete replies.

The observed echo payload rate was approximately **144.3 KiB/s each direction**,
using 15,000,000 bytes divided by the host elapsed 101.519035580 seconds and 1024.
That elapsed includes the initial 200-ms RX stall. This is one bounded echo
measurement with backpressure and integrity enabled, not a line-rate/peak
throughput claim, a CPU-use benchmark or a full performance qualification.

Both real API checkers reported `ok:true`, `gate_mask:31`, `checked:1`,
`successful_valid_writes:1`, with one 1500-byte valid exchange. Checks covered:
zero TX EINVAL 22, oversize TX EMSGSIZE 90, exclusive second open EBUSY 16,
short RX EMSGSIZE 90, safe PROT_NONE usercopy EFAULT 14, retained complete payload
and identities/counters across close/reopen, then successful full receive.
These are physical driver/syscall results, not the local model's 56 checks.

The parent transferred the **1,105,920-byte** helper tar to the guest **only
through mailbox packets** (738 receive packets), verified SHA-256
`7f85c1977340d68a9fe77d340e0b82acf19b14ca1ebf03de4b0f430de24820ab`,
and checked the extracted RV64 binaries against `helper-riscv-hashes.txt`.
`boot2-tools-receipt.log` records transfer and hash PASS. The subsequent
AF_UNIX selftest's intentional corruption failures are expected negative tests,
not live-network failures. Reviewed sources are retained in
[qualification/](../../src/Maxion/packet/qualification/README.md); source
hashes, binary hashes and physical results are different evidence classes.

## Host-referenced clock evidence

Boot1 had 101 bracketed CSR_TIME samples plus 31 samples over roughly 30 host
seconds. `boot1-timer-analysis.json` gives these independent host-clock bounds:

| Series | Frequency lower / upper (Hz) | Midpoint regression (Hz) |
|---|---|---|
| 101 samples | 9,325,083.010 / 9,334,364.874 | 9,330,271.954 |
| 31 long-series samples | 9,326,947.970 / 9,332,424.536 | 9,329,903.306 |

Both contain 9,330,000 Hz. The old-DT guest sleep 30 took 11.999485490 host
seconds, confirming approximately 2.5x-fast software time. Its guest-local
elapsed/deadline/RTT numbers remain miscalibrated and are not wall-clock evidence.

The fresh boot2 DT reported 9,330,000 Hz. Host-timed sleep 10 twice took
9.999616008 / 9.999703895 seconds; sleep 30 twice took
29.998593285 / 29.999689932 seconds. Evidence:
`boot1-timer{,long}-host.jsonl`, `boot1-sleep30.json`,
`boot2-sleep{10,30}-{1,2}.json`, `boot2-console-summary.log`.
See [ClockValidation.md](ClockValidation.md) for the separately owned clock
analysis. This is a nominal validated timer interpretation on one board, not
exact crystal/CPU frequency calibration or a PLL change.

## Isolated IPv4 TUN qualification and cleanup

The parent independently verified separate host and guest network namespaces.
The pinned guest BusyBox lacked `ip netns`, `ip tuntap` and `nc` UDP capability;
the generic namespace sketch was **not** used as if supported. Actual guest
setup used BusyBox `unshare -n`, a verified namespace keeper, a pinned namespace
fd8 and `nsenter -F -n/proc/self/fd/8`. Its initial multi-path `readlink` usage
failed; individual reads and the explicit isolation comparison then passed.
Namespace identity was verified independently of the helper's PID1 heuristic.

The bridges created nonpersistent `mxp0` TUNs (MTU 1500), with documentation
addresses 192.0.2.1/32 and 192.0.2.2/32 and explicit peer routes. Only loopback and
test TUN were present; no root-network fallback, default-route change, uplink,
NAT or forwarding was introduced. IP applications ran inside those verified
namespaces; the bounded helper supplied UDP/TCP rather than an assumed `nc -u`.

| Traffic, tested in both client directions | Result |
|---|---|
| IPv4 ping, payload 1 and 1472, 3 packets per case | 0% loss in all four cases |
| UDP connected DF, 16 x 1 and 16 x 1472 | Both peers integrity PASS, 16 checked, 16 / 23,552 bytes |
| TCP finite echo stream plus EOF, 16 x 1 and 16 x 1460 | Both peers integrity PASS, 16 checked, 16 / 23,360 bytes |
| Each bridge bounded 180 seconds | exit 0, 222 packet TX and 222 RX; matching TUN counters; both pending queues 0 |

Evidence: `boot2-{host,guest}-netns-preflight.log`,
`boot2-guest-netns-proof.log`, `boot2-{host,guest}-tun-config.log`,
`boot2-ping-{host,guest}-{1,1472}.log`, `boot2-{udp,tcp}-*` client/server
receipts, `boot2-tun-host.{json,rc}`, `boot2-tun-guest-stop.log`.
These finite echo/integrity exchanges are not a large TCP file-transfer or
bridge-restart qualification, and their timings are not line-rate benchmarks.

Both bridges expired normally with no pending packets. Nonpersistent TUNs
disappeared automatically. The guest keeper was identity/start-time checked
before owned TERM (expected rc 143), fd8 was closed, and the test namespaces were
removed. The first host root-network comparison failed with parser
`KeyError: 'address'`; the corrected JSON comparison passed:
**host primary interfaces, MTUs, addresses and routes unchanged; test namespace
removed**. Evidence: `boot2-{host,guest}-netns-cleanup.log`,
`boot2-host-root-network-proof.log`. Preserve that correction rather than
counting the failed comparison as PASS. Network cleanup does not quiesce the
kernel packet workers.

## Coordinated shutdown and completed qualification-phase handoff

After all boot2 traffic, `boot2-after-traffic-health.log` reports host UP/UP
(3/3), fault_reason 0 and faults 0, cumulative TX 14,575 / RX 13,837 packets and
TX 19,242,514 / RX 18,138,210 bytes. These are **all-traffic** driver counters,
including asymmetric helper transfer and timer exchanges, not the symmetric
soak-only totals. DM14 (firmware revision query) succeeded while the guest
kernel/session remained UP. This bounded management interaction does not
establish SDK allocator/workload coexistence.

Boot1 guest QUIESCE returned exit 0, local QUIESCING, fault_reason 0, terminal
readiness. The host deliberately retained its owner fd, invoked QUIESCE twice
on that same fd and obtained identical successful cached receipts, proving the
tested idempotent local fence. Guest peer state still showed its last UP
snapshot; it was **not** a fresh claim that the host was quiescent.
The subsequent parent DM STOP succeeded with the reported eviction result 0;
a second cold initialization used new firmware/host/guest identities.
Evidence: `boot1-quiesce-{guest,host}.log`, `boot1-stop.log` and boot2 public
status/receipt logs.

Boot2 repeated the same shutdown sequence after the final soak. The guest
QUIESCE returned exit 0 and local state 4/fault_reason 0; the held-fd host
QUIESCE and repeat both reported `ok:true`, local state 4/fault_reason 0 with
identical cached receipts. `boot2-stop.log` then reports STOP status 0,
latency 757 us, cores[0..3] 0000, followed by status 0 with cores still stopped.
Evidence: `boot2-quiesce-{guest,host}.log`, `boot2-stop.log`.

This demonstrates explicit coordinated cold recovery, **not** transparent
reopen/restart of a quiesced endpoint. Closing an fd preserves the kernel
session; QUIESCE stops only that local driver, clears no shared indexes/page
and does not stop Linux or guarantee outstanding delivery. Both drivers and
all other accessors require separate fencing before maintenance.

The parent confirms a final `rsoc` without arming; `final-unarmed-pmic.log`
records `SOC reset`. The capture helper was used in capture-only mode, not to
send ARM. The first invocation requested 120 seconds, less than the default
prompt wait 180 seconds, and was rejected **before opening ports** by bounded
argument validation (`final-unarmed-invalid-args.log`); no reset occurred on
that failed invocation. The duration was corrected to 180 seconds. This is a
tool argument error, not a hardware fault or a second reset.

The parent subsequently confirmed the following final qualification-phase
results **as of October 10, 2026, 10:13:20 PDT**:

| Final check | Result / public evidence |
|---|---|
| Unarmed experimental BL2 `e9495ec`, default-SKIP, host-up | PASS; `final-unarmed-console.log`, `final-unarmed-host-up-stop.log` and parent confirmation |
| STOP on the fresh cold stub | status 0, warm reset value 1, core bits 0000, cold value 1; subsequent status 0; `final-unarmed-host-up-stop.log` |
| Management firmware boot status | Success; `final-unarmed-health.log` |
| Actual PCIe SDK code-loading smoke | All three tests passed, exit 0; `final-sdk-code-loading.log` |
| Installed new module, packet feature off | `mx_packet=N`, no packet endpoint; `final-handoff.log` |
| Card/host cleanup | All Maxion core bits 0000, no test namespace/device users, Docker process list empty, no ET errors in captured final dmesg; `final-handoff.log` and parent confirmation |
| Local consoles | All four UARTs free; `final-uart-users.log`, `final-local-handoff.log` |

The SDK test used the pinned image ID
`sha256:5917881f160db80a810cb060f20d4e809f69e4979ff2724e0aeefa8478d40ca8`
(`sdk-image-id.log`) and actual `--mode=pcie`, not a software device-layer
simulation. `TestCodeLoading.LoadKernel`, `KernelWithBss` and `MultipleLoads`
all passed; the last loaded/unloaded 100 kernels. No privileged container was
required. This smoke ran **after** packet shutdown with Maxion stopped: it
validates the tested post-maintenance SDK path, not SDK allocation coexistence
with a running Maxion Linux/packet session or every SDK workload.

**Retained state, not rollback:** experimental Linux-capable BL2 `e9495ec`
remained flashed, with its default-SKIP interlock unarmed. The new host module
remained installed (SHA-256 `37b92aa76166442a153bfb33eefa1d0486d4ebc52c03efb63077e8834b522565`,
srcversion `50F637FD29A6F11598ED520`), default-off, with management/operations
available and no packet endpoint. The old module remained in the host-root
maintenance backup area. The provenance-compatible production OTA5 image
remained preserved locally as `production-base.bin` in the evidence run;
neither firmware nor module was rolled back.

The parent confirmed removal of fresh boot2 seed-bearing wrapper/DTB outputs
from both host and local private areas and restoration of the original
pre-maintenance staging DTB with mode 0600. The report author did not inspect
those private files; the restored DTB is not a reusable packet-bootstrap input.
Namespace cleanup, pinned guest keeper TERM 143/fd close and unchanged root
networking are recorded above.

The final soak, both boot2 fences/STOP, unarmed post-reset checks, SDK smoke and
handoff are accepted from their own evidence. **This closes the bounded
qualification phase at the recorded timestamp**, not the broader qualification
limits or any future bandwidth experiment. Later hardware activity must not be
read back into this historical handoff.

## Reproduction without replay

Read [status](MailboxPacketStatus.md), [host guidance](../../../et-driver/README.md),
[guest/bootstrap guidance](../../src/Maxion/linux/PacketDriver.md),
[packet tool guidance](../../src/Maxion/packet/README.md) and
[qualification helpers](../../src/Maxion/packet/qualification/README.md).
The status report preserves the offline counts, sanitizer results and build
entrypoints; they remain distinct from this physical run.

Another physical run is a new parent-authorized maintenance session, not a
replay of these logs: revalidate ownership/memory/recovery, current artifacts,
cold firmware capability and mapping, fresh live-OFFER bootstrap, one Linux CPU
and host-calibrated timing before raw/API and then isolated IP tests. Do not
copy saved identity, challenge, DT or seed commands. Keep both endpoint
receipts and exit status, then separately fence/STOP/reset and document handoff.
There is no automatic hardware test, reset, network activation or authorization
in this report.
