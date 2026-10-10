# Maxion packet userspace tools (opt-in)

This directory owns only tools/documentation/build inputs. It does not modify
firmware, the drivers, DT/initramfs builders, networking, or the working baseline.
It uses the single shared `et-common-libs/include/transports/mxpacket/{abi,api,uapi}.h`,
including `MXP_IOC_GET_INFO` and its fixed 192-byte structure. There is no private
ioctl or transport ABI. Builds/tests never deploy or activate hardware.
An authorized October 10, 2026 run qualified a **single-core, single-card**
packet/IP path; see
[hardware evidence and scope](../../../doc/Maxion/MailboxPacketHardwareQualification.md).
Future deployments still require exclusive ownership and the reviewed
firmware/bootstrap/recovery gates below.

## Build and package, without touching the baseline

From this directory:

```sh
make all
make test
make test-sanitize
make initramfs-inputs
```

Defaults: `cc` for x86-64 and `riscv64-linux-gnu-gcc -static` for the guest.
`make all` also builds `x86_64-static` tools for an older-glibc hardware host;
the normal dynamic `x86_64` tools are for local tests/shim use. Either use the
static host build or rebuild with the actual host toolchain before deployment;
do not assume local dynamic binaries are compatible with that host's libc.
Override `HOST_CC`, `RISCV_CC`, `CFLAGS`, or `OUT` as appropriate. Artifacts go
only to `/var/lib/shelley/work/mx-packet/tools/{x86_64,x86_64-static,riscv64,sanitize}/`.
There are no automatic install/deploy/test-after-build steps. The normal test
suite uses local AF_UNIX seqpacket socketpairs, temporary regular files, and
an **TEST_ONLY offline** GET_INFO/read/write shim. Bootstrap tests explicitly
open `/dev/null` with that ioctl shim, never a physical driver. No test opens an actual packet
device or `/dev/net/tun`, uses SSH/UART, changes interfaces/routes, or inserts a
module. ASan/UBSan runs the same executable tests. `mock-info.so` is not a
production tool and must not be packaged or preloaded on hardware.

`initramfs-install.tsv` lists source, destination and mode for the parent/guest
packager; `initramfs-inputs.sha256` records binary hashes. Copy the **static
RISC-V** binaries into a new initramfs root's `/usr/bin/mxpctl` and
`/usr/bin/mxp-tun` with mode0755, before the parent invokes its approved archive
builder. Do not copy host binaries or test fixtures. Do not modify the original
`build-initramfs.sh` or `init`, do not enable a daemon, and do not overwrite saved
initramfs inputs. This directory intentionally supplies no automatic startup
service. Merely installing binaries creates neither an open endpoint nor TUN.

## Endpoint and error semantics

Every operational command requires exactly one explicit `--device PATH`,
`--fd N`, or `--unix PATH`. There is **no default `/dev` access**. `--help`
returns before opening any endpoint. Inherited fds must be exclusively owned;
these tools set them nonblocking (the flag affects their shared open-file
description), then close their process's reference on exit. A socket backend
must be AF_UNIX `SOCK_SEQPACKET`, never a byte-stream socket. `--unix` connects
to an explicitly named mock server; it does not start a listening service.
Connections are nonblocking and fail immediately if the local listener is full.

Packet operations retain whole-packet boundaries, validate the returned size,
and reject partial writes, truncation and EOF. Driver `ENOTCONN` is negotiating,
`EAGAIN` is lack of space/data; both retry only within the
`CLOCK_MONOTONIC` deadline of the **machine running that tool**. `EMSGSIZE` is a
short/oversized packet,
`EIO` a terminal fault and `ENODEV` removal; these exit unsuccessfully without
reopening/resetting. Poll error/hangup is terminal. Generic POLLOUT promises
only a minimum packet fits, not1500 bytes, so unsuccessful writes are throttled
rather than busy-spinning. On the guest, echo/server/bridge deadlines and elapsed
values **are provisional** while the DT timebase is known to be about2.5x wrong.
Use generous guest timeouts and supervision from the actual host until calibrated;
guest CLOCK_MONOTONIC is not independent wall-clock evidence. The canonical
DT now uses the host-validated 9,330,000-Hz value; the 2.5x warning applies to
historical 3,733,333-Hz DTs. Revalidate clocks for other configurations. Only actual
HOST-client timestamps/time intervals are wall-clock evidence in this setup.
A deadline is a local test stop condition, not proof of peer loss or card fault.
No session reset, direct SRAM access, index manipulation or clock calibration
ioctl exists here. The explicit one-way quiesce ioctl is described below.
An enqueued packet is not proof of delivery across reset/removal.

Limits are intentionally fixed: payload1..1500, burst outstanding1..64, echo one
pending packet, TUN eight packets per direction. The burst client reads replies
while writes are backpressured, except during the explicit **finite** RX stall.
The kernel drivers must independently continue their RX/credit workers while
userspace waits for writes. Closing an application is not a session restart.
Failure exits1, invalid arguments exit2; help exits0. Successful integrity
clients report `ok:true`, packet/byte counters, checked packets, EAGAIN,
ENOTCONN, and machine-local elapsed nanoseconds as JSON (provisional on guest). On failure `checked` counts
packets received so far (the final failed packet can be included); only
`ok:true` plus exit0 establishes a successful test. Echo/receive do not claim
integrity checking. Binary transfers and timer samples reserve stdout for their
payload/sample lines; their summary goes to stderr.

## Raw packets first (manual examples, NOT a hardware test authorization)

The parent must establish UART ownership/maintenance approval and validated
firmware capability/bootstrap/current session first. Substitute the actual host
endpoint; the guest driver's documented endpoint is `/dev/et_mx_packet`.
Opening is an explicit parent action, not a build/test side effect.

```sh
# Either endpoint; works during OFFER/negotiation. Numeric state/role fields
# have the meanings in the shared ABI. Identities are four numeric words.
mxpctl status --device "$PACKET_DEVICE"

# Guest: 1500 raw echo packets, with a bounded overall deadline.
mxpctl echo --device /dev/et_mx_packet --count 1500 --timeout-ms 60000
# Host: one deterministic binary packet of each length1..1500.
mxpctl sweep --device "$PACKET_DEVICE" --timeout-ms 60000
```

Both endpoint drivers permit one transport owner: stop/complete the echo tool
before querying guest status or running another guest tool. To query the same
session while a long server owns its fd would require explicit application fd
sharing; tools do not bypass exclusive open enforcement.

The binary generator fixes its seed, embeds a LE sequence when length>=8, and
includes all256 byte values in sufficiently long packets. Every reply must
match the entire expected length and contents; NUL/high-bit bytes are not text.
Length1..7 cannot contain a complete sequence identity, and finite deterministic
patterns are not a cryptographic stale-session detector; the kernel ABI owns
identity/sequence/CRC validation. A sweep exercises wrap through varying record
sizes, but is **not** the core's exhaustive aligned-start test. Repeat passes
with `--count N` and multiply the server count by1500.

```sh
# Guest echo for a bounded burst test:
mxpctl echo --device /dev/et_mx_packet --count 256 --timeout-ms 60000
# Host intentionally withholds RX briefly to observe actual write backpressure:
mxpctl burst --device "$PACKET_DEVICE" --count 256 --length 1500 \
    --window 64 --stall-ms 200 --require-backpressure --timeout-ms 60000
```

`--require-backpressure` fails if no TX EAGAIN is observed; this is an observed
endpoint condition, not a proof the hardware ring alone became full (driver
queues and application scheduling affect it). Stall<timeout is required.
A burst window and RX stall never cause unbounded local packet allocation.
Use no competing management/device owner or reset during a test.

## Raw input/file transfers

`send` sends each input read (up to `--length`, default1500) as one packet;
`recv` concatenates whole packets until exactly `--bytes N`. **There is no
application EOF/control packet**. A receiver must know the exact file size;
an oversized final packet is an error, not a silently truncated transfer.
Empty input sends zero packets; `recv --bytes 0` creates an empty output.
Transfer summaries go to stderr; no JSON is mixed into binary stdout.

```sh
# Guest receiver (N obtained by the parent from the host input file):
mxpctl recv --device /dev/et_mx_packet --bytes "$N" --output /tmp/received.bin \
    --timeout-ms 60000
# Host sends binary content. Compare hashes independently after transfer.
mxpctl send --device "$PACKET_DEVICE" --input input.bin --timeout-ms 60000
```

`--input -`/`--output -` explicitly select stdin/stdout; stream readiness and
packet waits use the same total deadline. Kernel regular-file reads/writes can
still block inside the filesystem (O_NONBLOCK is not a hard real-time promise).
`file-echo --input FILE [--output FILE]` sends each chunk, checks the raw echo
byte-for-byte, and optionally writes a verified copy. The peer is ordinary
`echo`; for a regular input with chunk1500 its count is `ceil(size/1500)`.
Do not use the same file for input and output; outputs are explicitly replaced
(mode0600 for newly created files). These utilities provide integrity testing,
not authenticated/encrypted or resumable file transfer.

## CSR_TIME query and optional diagnostic packet exchange

```sh
mxpctl raw-time --device /dev/et_mx_packet
```

This uses only shared GET_INFO, returns raw_time and raw_time_valid, and exits
unsuccessfully when the valid flag is absent. Host GET_INFO has raw_time0 and
validfalse; host TSC/guest CLOCK_MONOTONIC are never substituted. JSON integers
are exact decimal u64; consumers must avoid JavaScript's53-bit-number truncation.
`compiled_abi` is a tool build constant, not an independently discovered physical
mapping. UAPI has no physical base/size field, and these tools do not invent one.

Optional timer packet protocol (application data, **not** a new mailbox ABI):
request16 bytes = ASCII `MXPTIME1`, followed by LE u64 request ID.
Reply32 bytes echoes those16 bytes, then LE u64 valid(0/1), LE u64 raw_time.
Only `echo --timer` recognizes this packet; ordinary echo remains byte-for-byte.
The server invokes GET_INFO immediately after receiving the request, before
writing the reply. That sample is kernel CSR_TIME at ioctl time after packet
receipt, **not** the exact SRAM arrival instant or a driver ISR timestamp.

```sh
# Guest server, then host client on its own machine:
mxpctl echo --timer --device /dev/et_mx_packet --count 20 --timeout-ms 60000
mxpctl timer --device "$PACKET_DEVICE" --count 20 --interval-ms 100 \
    --timeout-ms 60000 > timer-samples.jsonl
```

Run this client on the actual host: each client line gives host_send_ns,
host_recv_ns, RTT, raw_time and valid. Those field names assume a host client;
running `timer` on the guest does not make its local clock a host reference.
Guest server timeout behavior remains provisional; supervise from the host.
The sample must lie temporally within the host bracket; transport/driver/server
queue delays widen it. Compare tick differences with the corresponding host
brackets across many samples. No frequency, tick-to-seconds conversion or
calibration conclusion is guessed. Offline timer tests use synthetic rawticks
from the local host solely to verify application flow, not the Maxion timer.
`echo --timer` on a seqpacket mock needs the offline shim because real GET_INFO
is absent; the production tool reports unsupported ioctl instead of fabricating
status. Do not reserve arbitrary production payloads for diagnostics implicitly.

## Separate TUN bridge (manual isolated-namespace setup only)

`mxp-tun` is deliberately **not** part of raw packet qualification or startup.
It handles complete IP packets, `IFF_TUN|IFF_NO_PI`, never Ethernet/TAP, packet
information prefixes or VNET_HDR. It requests zero TUN offloads and validates an
existing supplied TUN fd's flags. Interface MTU must already be<=requested
`--mtu`<=1500; the executable does not set MTU, addresses, routes or link state.
It uses bounded8-packet queues in each direction and nonblocking reads/writes.
When packet TX is full, packet RX and TUN TX still poll/progress; when a bounded
queue fills, input is backpressured. Oversized packets fail, never truncate.
**Default `--active-poll-us 0` (also when omitted) restores the original legacy
policy:** `poll(...,10)` and a single unchecked/non-restarted1-ms `nanosleep`
after **every** positive nonterminal poll, including requested RX. The standalone
RX-no-sleep default regressed TCP with the legacy drivers and is not retained.
Legacy duration waits retain their original possible10-ms poll/1-ms sleep
overshoot; no high-resolution wait or additional clock reads enter that path.

**Explicit opt-in:** `--active-poll-us N`, N50..10000
(microseconds), enables `ppoll` with a positive timespec relative timeout.
Each successful whole-packet read into a bounded queue **or** successful
whole-packet destination write renews a20-ms recent-traffic window on local
CLOCK_MONOTONIC. Readiness alone, EAGAIN, ENOTCONN, EINTR, failed I/O and poll
timeouts never renew it. While within that window, wait N microseconds;
otherwise wait the original10 ms. Active waits are also capped at window
expiry; all enabled-mode waits/pauses are capped at remaining duration, with
no wait issued once the deadline is reached (no zero-time polling/busy loop).
These are requested timeout values, not scheduler latency guarantees.

Enabled mode attempts requested RX immediately without an intervening sleep.
OUT-only/non-requested-RX positive wakeups yield for N microseconds while active,
or1 ms while idle, because generic POLLOUT need not fit the queued frame.
If requested RX then yields **no useful progress**, the same finite pause occurs
*after* the immediate read attempt, before repolling; sticky false-readable hints
cannot busy-spin either. Active pauses are capped at window expiry and duration.
Interrupted enabled-mode pauses resume only their remaining bounded interval,
unless SIGINT/TERM or duration stops the bridge; other sleep errors are fatal.
Interrupted ppoll returns to the pump/deadline check; other ppoll errors are
fatal, with no silent legacy fallback. Requested ERR/NVAL and HUP without IN
remain terminal; HUP+IN gets the same whole-packet drain/EOF handling as before.
Linux/glibc support is required; `_GNU_SOURCE` exposes ppoll, and local Linux
`fs/select.c` uses the timespec deadline and high-resolution poll wait path.
This changes no kernel/ABI, queue size, one-packet-per-direction fairness,
packet validation, or error/delivery semantics.

The October 10, 2026 [performance qualification](../../../doc/Maxion/MailboxPacketPerformance.md)
tested N1000,250,100 with the read/poll-demand-RX drivers, whose periodic worker
remains unchanged. **N250 was selected for that single-core configuration**;
use the option on both bridges within the already verified isolated namespaces.
The default remains0 for legacy-driver compatibility, not an automatic fast-mode
selection. Whole-byte verification, long duplex stress and CPU-contention checks
passed; finite goodput samples are not a universal optimum or PCIe-capacity
claim. Requalify timing/CPU cost on other configurations. Offline virtual-time
tests are not performance evidence; old-driver RX pacing demonstrably matters.
Default duration is10000 **machine-local CLOCK_MONOTONIC** milliseconds; use a
generous `--duration-ms` and host supervision for guest sessions until calibrated. SIGINT/TERM terminates; pending local queue
counts are reported/discarded, not falsely declared delivered. No reset occurs.

`test-bridge.py` runs the actual bridge/packet I/O against TEST_ONLY syscall
wrappers with virtual time: enabled RX/default RX sleep, eight-slot pressure in
both directions, fairness and packet order, window expiry/renewal, N boundaries,
invalid arguments, false IN/OUT yielding, finite remaining-deadline clamps,
interrupted polls/sleeps, signals and terminal/I/O faults. It is included in
`make test`/`make test-sanitize`. For an exact historical default control, extract
the original pre-RX-skip source from commit `c202404` to an offline scratch file
and pass `--legacy-source /absolute/path/mxp-tun.c`: all50 default cases compare
compiled-original/current syscall traces, virtual timing and JSON byte-for-byte.
Use a unique `--out`/Makefile `OUT`; do not overwrite phase-comparison binaries.

Only `--tun NAME` opens `/dev/net/tun` and explicitly attaches/creates that named
TUN. `--tun-fd N` accepts an already-opened TUN fd or local seqpacket mock; it
does not open `/dev/net/tun`. No VNET_HDR means GSO packets are not supported.
The bridge does not fragment IP, implement NAT, or protect against hostile IP
traffic; keep it in an isolated network namespace, with approved device access.

**Alternative iproute2 operator sketch, after approving network testing:**
On each Linux endpoint, a root operator creates a new isolated namespace and a
persistent TUN, manually sets MTU and test-only addresses/link state, then runs
the bridge *inside* that namespace. Example host side (choose unique names):

```sh
ip netns add mxpacket-test
ip netns exec mxpacket-test sysctl -qw net.ipv6.conf.all.disable_ipv6=1 \
    net.ipv6.conf.default.disable_ipv6=1 net.ipv4.ip_forward=0
ip netns exec mxpacket-test ip tuntap add dev mxp0 mode tun
ip netns exec mxpacket-test ip link set dev mxp0 mtu 1500
ip netns exec mxpacket-test ip addr add 192.0.2.1/32 peer 192.0.2.2/32 dev mxp0
ip netns exec mxpacket-test ip link set dev mxp0 up
ip netns exec mxpacket-test mxp-tun --device "$PACKET_DEVICE" --tun mxp0 \
    --mtu 1500 --duration-ms 60000
```

On the guest use a similarly isolated namespace/TUN with `192.0.2.2/32` and
peer `192.0.2.1/32`; the peer route follows that explicit address operation. Do **not**
add a default route, veth uplink, NAT, forwarding or host-interface changes.
Guest packaging must supply a namespace-capable `ip` utility and kernel
CONFIG_NET_NS plus CONFIG_TUN for this optional namespace recipe; the raw tools
require neither. If these are absent, leave networking inactive until reviewed
packaging/kernel changes exist. The supplied BusyBox lacks `ip netns`,
`ip tuntap` and UDP `nc`. The qualified alternative used `unshare -n`, a pinned
namespace fd and `nsenter -F`, with **nonpersistent TUNs created by the bridges**.
Verify the entered namespace, interfaces and routes before IP traffic; never
fall back to the primary namespace. See the hardware evidence for that sequence
and [qualification tools](qualification/README.md) for bounded API/UDP/TCP tests.
After stopping the bridges, the operator deletes only the test namespaces/TUNs.
No such command is run by make, tests, packaging, or help.

## Explicit driver quiesce before approved maintenance

`mxpctl quiesce --device PATH` invokes the single shared
`MXP_IOC_QUIESCE = _IO('M',0x71)` and then GET_INFO on **the same still-open fd**.
On success it prints one JSON line with `command:"quiesce"`, `ok:true` and all
GET_INFO fields; those fields are the driver's actual post-operation snapshot,
not fabricated readiness. `--fd N` can explicitly use an existing inherited
owner fd; there is no internal reopen. Quiesce is **one-way local shutdown**:
the driver stops/drains its packet MMIO/worker and wakes waiters. It does not
reset/clear the page, restart the card, renegotiate, guarantee delivery, or
prove the peer driver has completed its own shutdown. Repeating the ioctl is
idempotent; it never reactivates the session. A successful GET_INFO may expose
QUIESCING or a preexisting terminal fault; inspect the receipt instead of
assuming a clean healthy state.

Only this explicit command issues QUIESCE. Ordinary raw/status/bootstrap/TUN
commands, successful/failing exits and fd close **never** automatically quiesce;
closing an application fd keeps the kernel session/worker ownership. An ioctl
error fails without retry/reset and emits no successful receipt; shutdown could
already be partial/complete, so stop the maintenance sequence on ambiguity. If quiesce
succeeds but GET_INFO fails, exit is also unsuccessful and stderr explicitly
warns shutdown may already have completed: there is no rollback. The synchronous
ioctl/worker drain is kernel-controlled, not a hard user timeout; supervise both
host and guest operations from the host and do not proceed on ambiguous failure.

**Maintenance ordering, after explicit ownership approval:**

1. Stop/finish packet applications and TUN bridges; their close alone does not
   stop the kernel workers. Resolve the single-open owner before issuing the
   explicit command, or deliberately use an inherited existing fd.
2. **Acquire and retain the host fd before quiescing the guest.** In one
   persistent host shell, run `exec 9<>"$PACKET_DEVICE"` and
   `mxpctl status --fd 9`; inspect healthy UP/UP and empty receive state.
   Then on the guest run `mxpctl quiesce --device /dev/et_mx_packet` and inspect
   its successful receipt. Back in the **same host shell**, run
   `mxpctl quiesce --fd 9`, inspect that receipt, then `exec 9>&-`.
   Optional idempotence checks also use fd9 **before** closing it.
   Separate SSH invocations do not preserve that shell's fd.
   A new host open after guest QUIESCING can return **EPIPE**: do not use
   `quiesce --device` at that point. Require confirmed local worker shutdown on
   **both** endpoints; neither one receipt nor peer HUP substitutes for the
   other driver shutdown. This held-fd ordering passed on the board.
3. Only then may the parent proceed with the separately approved DM STOP/OTA
   maintenance sequence, including its UART/ownership/memory/drain prerequisites.
   This tool never runs DM, OTA, reset or hardware guards.

Do not insert quiesce into the fresh pristine-OFFER bootstrap sequence if you
intend that session to accept its first guest: terminal shutdown cannot be
undone by reopening a tool. Once a joined session is quiesced, recovery is the
externally coordinated cold firmware/card initialization procedure, not a
repeated Linux launch or implicit index reset. Guest init/initramfs builders
and maintenance sequencing remain parent/guest-owner responsibilities.

## Safe bootstrap producer (host-only, explicit live device)

`mxpctl bootstrap --device PATH --output NEWFILE [--timeout-ms N]` now supplies
that trusted-lab handoff. This is **not** a live boot/hardware authorization;
the operator must independently establish UART and exclusive card ownership.
Only explicit `--device` with a character fd and successful shared GET_INFO is
accepted. No `--fd`, socket, JSON, old DTS, stdin/stdout, raw-timer/TUN options,
seed-input, or production TEST_ONLY bypass exists. It neither maps/probes SRAM
nor starts/stops Linux. Pure serialization of arbitrary input is not exposed.

The producer requires v1/size192, roleHOST, localOFFER, peerDOWN, fault0,
ERROR/HUP and unknown readiness bitsclear, flags0/raw_time0, nonzero firmware ID
and host nonce, zero guest identity, zero TX/RX sequences, RXused0, bounded
aligned TXfree, all eight statisticszero and all reservedzero. These are strict
pre-join/prior-traffic rejection checks, not recovery actions. It samples fresh
GET_INFO before entropy acquisition, again afterward, and again after the
private artifact has been written/fsynced. All three validated192-byte snapshots
must match exactly. A change, claimed guest, quiesce/fault or timeout fails and
removes only its own newly created artifact; it does not reset/retry the card.
Compile-time assertions pin UAPI and agreed mailbox/discovery layout, and DTC
unit tests validate the canonical resource. No physical base/size is invented
as an ioctl or `/chosen` field.

The generated file wraps `#include "etsoc1-maxion-packet.dts"` and adds exactly:

* `esperanto,mxpacket-page-initialized;`
* `esperanto,mxpacket-abi = <1>;`
* `esperanto,mxpacket-fw-id = <word0 word1 word2 word3>;`
* `rng-seed = [32 fresh secret bytes];`

The seed comes exclusively from **host `getrandom(..., GRND_NONBLOCK)` after
CSPRNG initialization**, independently of public firmware IDs/nonces. EINTR and
short reads are handled; uninitialized entropy is retried only until the host
monotonic deadline. ENOSYS/other failures are fatal: no `/dev/urandom`, public
nonce, deterministic or time-based fallback. The file is `O_EXCL|O_NOFOLLOW`,
owned regular0600, never an overwritten existing path or stdout. Secret buffers
are wiped before exit. The small stdout JSON receipt contains **public**
firmware ID/host nonce/states and the number of samples, never seed bytes. Do
not confuse that receipt with a bootstrap input or stale-state permission.

The guest kernel may wait for initialized CSPRNG before choosing its boot ID.
Pinned Linux6.12 `drivers/char/random.c` has `trust_bootloader=true` and credits
`add_bootloader_randomness`; `drivers/of/fdt.c` consumes `/chosen/rng-seed` and
nops that property in its initial FDT copy. The wrapper's default BOOTARGS
explicitly includes `maxcpus=1 random.trust_bootloader=on`. The launcher can
replace BOOTARGS, so the parent must explicitly retain **both** in its actual
trusted-lab launch arguments; defaults are not a launcher override guarantee.
Trusting the host boot producer is deliberate here, not general permission to
credit arbitrary external DT seeds. Nopping the guest copy does not erase host
DTS/DTB, transport traces, other staging copies or crash dumps.

**Unexecuted operator outline, only after ownership/maintenance approval:**

```sh
# Use an approved private scratch directory outside any repo/evidence collector.
# umask applies to CPP/DTB and receipt artifacts as well as the0600 source.
umask 077
PRIVATE=$(mktemp -d /approved/private/scratch/mxpacket.XXXXXX)
mxpctl bootstrap --device "$PACKET_DEVICE" --output "$PRIVATE/boot.dts" \
    --timeout-ms 10000 > "$PRIVATE/public-receipt.json"
# Require exit0 before using the new artifact. Never cat/log the generated DTS.
cpp -nostdinc -undef -x assembler-with-cpp -I "$CANONICAL_MAXION_LINUX_DIR" \
    '-DBOOTARGS="earlycon=sbi console=ttyS0,115200n8 no4lvl maxcpus=1 random.trust_bootloader=on"' \
    "$PRIVATE/boot.dts" -o "$PRIVATE/boot.pp.dts"
dtc -I dts -O dtb -o "$PRIVATE/boot.dtb" "$PRIVATE/boot.pp.dts"
# Immediately before staging, make a fresh explicit live status query.
mxpctl status --device "$PACKET_DEVICE" > "$PRIVATE/pre-stage-status.json"
```

Before the first staged STOP/START the parent compares that fresh status to the
**just-created** receipt: same firmware ID/host nonce, HOST/OFFER + peerDOWN,
no fault/error/hangup, no guest claim, no traffic/cursors/sequences/statistics.
A failed comparison stops the operation; do not reinterpret a stale artifact,
just regenerate later within a coordinated valid fresh boot. Keep the entire
producer/CPP/DTB/pre-stage-check/staging sequence fresh and exclusive. The three
producer snapshots cover its own operation only; there is no lease, attestation
of malicious root, atomic reset fence or promise against concurrent reset after
the final query. A reset/owner change/boot abort invalidates all outputs. Do not
reuse the seed or wrapper/DTB even if an aborted boot did not reach Linux. Clean
up private artifacts and staging copies after this one boot, under the parent's
explicit packaging/cleanup ownership. Do not run the outline as a build step.

Never print seed-bearing DTS/CPP/DTB to chat, console, logs, git, shared artifacts
or debug traces; do not retain them in evidence directories, backups or crash
reports. CPP/DTC errors can contain source context, so run them only in the
private operator context and do not forward unredacted diagnostics. Do not
inspect `/chosen/rng-seed` with a logging command. Public status/receipt fields
can be recorded separately without revealing the seed. No initramfs builder,
init, launcher, guest DT/config or hardware changes are made here.

Offline bootstrap tests are clearly TEST_ONLY: `/dev/null` + the preload ioctl
fixture, actual initialized host getrandom, private temporary artifacts removed
at test completion, no retained test seed. They reject malformed/state/identity/
traffic snapshots, changes on sample2/sample3, failed/uninitialized randomness,
existing/symlink output and non-device inputs, and compile wrappers with CPP+DTC
when available. The fixture is never installed or a production CLI bypass.

## Evidence and remaining deployment gates

Offline normal and ASan/UBSan suites check all1500 binary lengths, the actual C
server/client, independent patterns, real local-socket burst pressure, fault/
truncation/corruption, host deadlines, fixed UAPI JSON/raw flag, driver-style
ENOTCONN/EAGAIN and terminal error injection, diagnostic timestamps, binary
file transfers, the real TUN packet pump via fake fds with queue-full RX
progress/MTU rejection, and7 bootstrap groups (including37 invalid snapshots and
14 second/final-snapshot changes) with private seed/output/DTC checks, plus
explicit-quiesce receipt/idempotence/error/default-no-quiesce checks. These prove
userspace flow only. **Never infer hardware throughput, latency, timer accuracy
or silicon ordering from mock tests or their local timing counters.** Static RISC-V outputs
were also executed on Maxion in the bounded hardware run linked above.

Required for each new hardware deployment: UART handoff and
exclusive maintenance ownership; reviewed mapping/discovery/firmware feature
build and cold-recovery procedure; trusted fresh guest bootstrap; built host/
guest drivers and dedicated initramfs packaging; real whole-packet/status/
CSR_TIME and bidirectional pressure tests; silicon ordering evidence; and a
separately approved isolated namespace network session if TUN is desired.
