# Manual qualification helpers (opt-in)

These production sources are copied **verbatim**, with reviewed SHA-256s in
`SHA256SUMS`, from `mx-packet/api-hw-check/mxp-api-check.c` and
`mx-packet/hw-netclock-offline/mxp-iptest.c`. They use normal Linux syscalls;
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

The two qualification test targets run 56 native API model/argument checks and
the IP helper's AF_UNIX-only selftest (eight positive pairs, two corruption
pairs, one oversized-datagram rejection). The sanitizer target uses ASan/UBSan.
The model includes unchanged production source behind test-only syscall
wrappers; EFAULT probes a real pipe into the real anonymous PROT_NONE mapping.
Other packet-driver behavior is simulated, not driver or silicon qualification.
Tests do not open physical endpoints/TUN, configure networking or execute RV64.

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
