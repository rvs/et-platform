# Manual qualification helpers (opt-in)

These sources are copied **verbatim**, with reviewed SHA-256s in
`SHA256SUMS`, from `mx-packet/api-hw-check/mxp-api-check.c` and
`mx-packet/hw-netclock-offline/mxp-iptest.c`, plus `mx-packet/bandwidth/`'s
`mxp-bandwidth.c` and separate `test-bandwidth.c` (October 10, 2026 exact-hash
software PASS in `INDEPENDENT-FINAL-REVIEW.md`). They use normal Linux syscalls;
the API checker uses only the authoritative shared GET_INFO ioctl, read/write
and poll. No private ABI, reset, QUIESCE, deployment or TUN-setup helper.
`REVIEW.md` is the original **offline** API review, retained verbatim; its
pre-hardware status and clock caveats describe that earlier review, not boot2.

## Reproduce locally

From `device-bootloaders/src/Maxion/packet`:

```sh
OUT=/tmp/mxp-qualification
make OUT="$OUT" hardware-tools
make OUT="$OUT" qualification-test
make OUT="$OUT" qualification-test-sanitize
(cd qualification && sha256sum -c SHA256SUMS)
```

`hardware-tools` builds only static binaries under
`OUT/qualification/{x86_64-static,riscv64}/`; it never executes them.
Override `HOST_CC`, `RISCV_CC`, `CFLAGS` and `OUT` as for the existing tools.
Neither `all` nor `initramfs-inputs` includes these helpers. Packaging/deployment
is a separate manual parent action; never package the offline model.

The two qualification test targets run 56 API model/argument checks and
the IP helper's AF_UNIX-only selftest (eight positive pairs, two corruption
pairs, one oversized-datagram rejection), plus the separate bandwidth model:
30 positive pairs (18 full 4-MiB pairs) and 87 negative/status/parser cases.
The sanitizer target uses ASan/UBSan, including bandwidth leak detection.
Only `test-bandwidth` compiles the TEST_ONLY syscall hooks; the production
benchmark has no mock/fd/selftest CLI or runtime model/device bypass.
Repository-relative shared includes and overridable `OUT` replace the frozen
deliverable's absolute build paths; reviewed C bytes are unchanged. Relocated
build binaries need fresh binary hashes/provenance before deployment: source
identity does not promise the original out-of-tree binary hashes.
The API model includes unchanged production source behind test-only syscall
wrappers; EFAULT probes a real pipe into the real anonymous PROT_NONE mapping.
Other packet-driver behavior is simulated, not driver or silicon qualification.
Tests do not open physical endpoints/TUN, configure networking or execute RV64.

## Manual finite bandwidth benchmark (parent only)

This is independent streaming with byte verification, **not echo**. Actual host
is always coordinator/client, guest always server, even for guest-to-host.
Explicit argv (matching peers; guest first, wait for stderr `event:ready`):

```text
mxp-bandwidth raw guest MODE 4194304 RUN_ID 180000 --device /dev/et_mx_packet
mxp-bandwidth raw host MODE 4194304 RUN_ID 180000 --device /absolute/host/device
mxp-bandwidth tcp guest MODE 4194304 RUN_ID 180000 --isolated-netns-confirmed
mxp-bandwidth tcp host MODE 4194304 RUN_ID 180000 --isolated-netns-confirmed
```

`MODE` is `host-to-guest`, `guest-to-host` or `duplex`; each pair uses identical
mode/count and a fresh nonzero u64 `RUN_ID`. Bounds: bytes1..67108864 per active
direction, timeout1..180000 ms (one unchanged local-monotonic deadline, including
startup). Plan **three trials/mode/transport, 4 MiB/active direction**: nine raw
pairs and nine TCP pairs, never concurrent pairs. Preserve all receipts/order/
durations and failures. Require **both exit0 and ok:true**, matching run/mode/
count, exact TX/RX and peer-verified totals (4194304 or0; duplex both4194304).
No auto retry/drain/reset/quiesce; closing is not driver shutdown.

Host `CLOCK_MONOTONIC` starts after checked READY, **before GO**, and freezes
after all expected useful RX is verified, TX submitted and peer DONE/count
checked. READY/setup/connect/UART are excluded. ACK/FINAL, raw empty-input and
healthy unchanged-session v1 GET_INFO, or TCP shutdown/EOF are **mandatory
untimed postchecks**, under the same deadline; any failure invalidates the pair
and suppresses successful rates despite the captured data interval. Guest
timing is local, never the primary denominator. Use host `host_elapsed_ns`:
`useful_bytes * 8 * 1000000000 / host_elapsed_ns`; duplex aggregate uses TX+RX
over that same interval. Parse u64 counters/ns with exact integers, not JS doubles.
Headers/control/TCP/IP overhead are not useful bytes; whole-invocation
`framed_*` or cumulative driver counters are not wire-bandwidth numerators.

Raw requires independently verified absolute character-device paths, exclusive
healthy UP/UP ownership and stable firmware/host/guest identities on both peers.
Raw frames carry **1452 useful bytes** plus48 header bytes at most1500 total;
TCP frames carry **64 KiB useful bytes** with partial stream I/O.

**Before any live TCP argv**, parent independently proves pinned, isolated
host/guest namespace identities and contents: only lo+mxp0, MTU1500, offloads
and IPv6 disabled, documentation peer-only addresses/routes, no uplink/default
route/NAT/forwarding/root-namespace fallback. Parent supervises bridges/helper
in those exact namespaces. Fixed host192.0.2.1/guest192.0.2.2, mxp0,
TCP40003; no setup by benchmark. PID1 namespace comparison and the explicit
confirmation argument are defense-in-depth/attestation, **not isolation proof**.
TCP helper issues **no GET_INFO**: parent must record/validate healthy
same-session packet pre/post snapshots around the bridge ownership window,
without competing for its exclusive fd. Gate all covered trials on successful
window postcheck; disclose shared-window bracketing, not in-process/per-trial
status. Retain an independent actual-host watchdog, bounded bridge lifetime
and approved cleanup; nine180s deadlines cannot fit a guaranteed600s window.
Require remaining-time headroom or STOP, not fewer/smaller trials or extensions.

Report median and min–max separately per transport/mode/direction, with duplex
sum labeled; never pool raw/TCP or substitute duration-weighted averaging.
4 MiB/three trials are finite samples, not steady-state proof; first-trial
cache/process effects and TCP ramp-up matter (no excluded data warmup).
Generation/verification CPU, copies/scheduling and bridge/stack work are timed.
Raw's **2 ms backpressure polling can pace one-way traffic**; different frame
sizes change CPU cost. **9.33 MHz is the calibrated CLINT timer, not CPU
frequency**. Results are verified application goodput, **not PCIe bandwidth**
or maximum transport capacity; model rates are not hardware estimates.

Integration-time October 10, 2026 raw matrix: all nine pairs PASS, 4 MiB per
active direction, three trials/mode; medians approximately **1.45 Mb/s H2G,
2.36 Mb/s G2H, 2.88 Mb/s aggregate duplex**. Those summary values do not
replace per-mode ranges/receipts. TCP bandwidth testing was not yet complete
at integration; the offline TCP-stream model did not establish hardware rates.
Integration itself performed only local builds/models, no hardware deployment.

That paragraph records the integration-time raw-only snapshot. The subsequent
[completed raw/TCP report](../../../../doc/Maxion/MailboxPacketBandwidth.md) and
[performance/integrity follow-up](../../../../doc/Maxion/MailboxPacketPerformance.md)
contain the later actual hardware results and handoffs. The frozen benchmark
sources here remain unchanged. The performance report separately identifies
its one-line 1-ms raw-polling derivative; do not combine that pacing experiment
with the unchanged benchmark or describe its gain as solely a driver change.

## Manual API test: one checker, one opposite echo

Parent alone must authorize and supervise hardware, verify current firmware/
bootstrap/session, correct architecture and exclusive endpoint ownership.
Require healthy UP/UP, no pending RX, no unrelated traffic or maintenance.
Finish all earlier owners. On the **opposite** endpoint, start ordinary echo:

```sh
mxpctl echo --device "$PEER_DEVICE" --count 1 --timeout-ms 60000
# Then, on the endpoint under test (mandatory, fixed-order arguments):
mxp-api-check --device "$TEST_DEVICE" --role host --timeout-ms 30000
# For a guest-under-test run, use --role guest instead.
```

Paths must be independently verified absolute character-device paths (no final
symlink). Timeout range is 1..600000 ms. Do not use timer echo, extra echo counts,
or opposing checkers. Wait for **both** processes to finish before reversing.
The checker sends exactly one 1500-byte valid packet, checks EBUSY/invalid TX,
short-read retention, safe PROT_NONE EFAULT retention and close/reopen retention.
PASS requires exit0 and `ok:true`, `gate_mask:31`, `checked:1`,
`successful_valid_writes:1` and all seven snapshots; peer echo must also pass.
Counters are exact u64 JSON integers; avoid 53-bit numeric truncation.

Failure may leave queued input; STOP and review, never blindly retry/drain,
increase echo count or automatically reset/quiesce. Closing is not shutdown.
External maintenance/fencing remains the parent's separate responsibility.

## Manual IP test: independently verified isolated namespaces only

Prerequisites on **both** endpoints: parent-verified dedicated network namespace,
only loopback and test `mxp0` TUN, IPv6 disabled, no outside interface/uplink,
no forwarding/NAT/default route and no root-network fallback. `mxp0` must already
have MTU1500, a documentation /32 address and explicit route to its peer:
host `192.0.2.1`, guest `192.0.2.2`. Parent separately configures the existing
bounded `mxp-tun` bridges and namespace lifetime; these helpers do no setup.
Guest clock calibration and actual host supervision are required.

The helper's `/proc/self/ns/net` versus `/proc/1/ns/net` comparison is
**defense-in-depth, not proof of isolation**: PID namespaces/containers can make
PID1 misleading. The parent must verify the actual pinned namespace identity,
interfaces, addresses and routes independently before running any IP command.

Run one matching server/client pair at a time **inside those verified
namespaces**, server first; wait for its ready event before starting the client:

```sh
# Guest server, host client; repeat with UDP size 1472:
mxp-iptest udp server 192.0.2.2 16 1
mxp-iptest udp client 192.0.2.1 16 1
# Likewise TCP, repeat with size 1460:
mxp-iptest tcp server 192.0.2.2 16 1
mxp-iptest tcp client 192.0.2.1 16 1
```

Reverse direction separately by making host the server and guest the client.
Fixed args: `udp|tcp server|client LOCAL_IP COUNT SIZE`, count1..64,
UDP size1..1472, TCP size1..1460. Only the two documentation addresses and
`mxp0` are accepted; UDP40001/TCP40002, numeric IPv4, explicit local binding,
no DNS/wildcard. UDP is connected stop-and-wait with DF; TCP checks finite
echo integrity plus EOF. Overall local-monotonic deadline is60s, not a hard
kernel-call timeout. Require exit0 and matching `ok:true`, `checked`, `bytes`,
`size` on **both** endpoints. Ping payloads1 and1472 are a separate manual
IPv4 check in the same isolation; no outside destination is authorized.

## Bounded hardware evidence

On October 10, 2026 the sole hardware operator (parent) completed corrected-clock
boot2: both architectures' API gate31 with one echo each, both-direction IPv4
ping payloads1/1472, UDP16x1/1472 DF and TCP16x1/1460, all receipts PASS.
Public evidence is located via
`/var/lib/shelley/work/mx-packet/current-hw-run`: `boot2-api*.json`,
`boot2-{udp,tcp}*-host.json` and corresponding `*-guest.log`.
These are bounded single-core development results, not throughput, SMP,
arbitrary networking or restart/reset-safety certification. Integration here
performed local builds/tests only; no SSH, UART, guard or hardware access.

## Native control and read-only features (separate explicit opt-in)

The [native probes](native/README.md) are separate from the frozen raw/echo,
IP and bandwidth tools above. Their production C/header bytes are retained
verbatim and pinned in `native/SOURCE_SHA256SUMS`; the existing `SHA256SUMS`
and frozen qualification sources are unchanged. No custom namespace mover or
parent-only orchestration code is included.

From the packet directory, with a new output tree:

```
make OUT=/absolute/new/output native-hardware-tools
make OUT=/absolute/new/output native-qualification-test
make OUT=/absolute/new/output native-qualification-test-sanitize
```

Host static paths:
`OUT/qualification/native/host/{mxp-native-check,mxp-net-features}`.
Guest static paths:
`OUT/qualification/native/rv64/{mxp-native-check,mxp-net-features}`.
These targets do not change `all`, `hardware-tools`, `initramfs-inputs` or
existing test dependencies; no target silently packages/deploys/runs live
probes. TEST_ONLY models stay in separate test-only binaries, never production.

Parent-only native control syntax:
`mxp-native-check --device /verified/absolute/control/path --role host|guest`.
Require exclusive healthy native UP/UP ownership and no unrelated traffic.
This is a **control-only**, ready=0, EBUSY/no-readiness/close-reopen probe,
not the raw packet/echo checker. Full PASS is exit0 and ok:true/gate_mask:63 with the
fixed complete syscall coverage. No QUIESCE/reset/network setup/auto-retry.
The separate `mxp-net-features --interface mxp0` must run inside the parent's
already verified isolated namespace and makes **no feature writes**.
It records native DEFAULT software features, without forcing historical
raw/TUN offload settings or claiming matched-policy throughput.

The parent reports actual healthy native gate63 on both endpoints and feature
reads on both endpoints passed. Those receipts and all hardware observations
remain parent-owned; this integration performed only offline builds/models.
The separate [native hardware report](../../../../doc/Maxion/MailboxPacketNativeNetdevQualification.md)
records exact deployed artifacts, measurements and handoff. See the native README for finite coverage,
observable-vs-instrumented limits and explicit RV64 execution gaps.
