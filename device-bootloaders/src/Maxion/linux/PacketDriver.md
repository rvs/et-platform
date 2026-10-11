# Built-in Maxion packet endpoint

This is an opt-in development path. A single-core, single-card hardware run
qualified raw packets, API retention/error gates and isolated IPv4 networking;
see [the evidence and limits](../../../doc/Maxion/MailboxPacketHardwareQualification.md).
This is not general silicon, SMP or SDK-coexistence certification. Deployment
still requires reviewed firmware discovery, bootstrap identity, mapping,
exclusive memory ownership and the maintenance/recovery plan.

## Reproducible build

Use Linux 6.12.112 and retain the baseline, including its source, untouched:

```sh
mkdir -p /var/lib/shelley/work/mx-packet/guest
cp --reflink=auto -a /tmp/mx/repro/linux \
    /var/lib/shelley/work/mx-packet/guest/linux
linux/build-linux.sh /var/lib/shelley/work/mx-packet/guest/linux \
    /var/lib/shelley/work/mx-packet/guest/linux-build
```

Run from `device-bootloaders/src/Maxion`. The destination must not exist before
copying (otherwise `cp` nests an extra `linux` directory). Do not use hardlinks.
`build-linux.sh` refuses the saved repro paths, installs the tracked driver and
copies the shared `et-common-libs/include/transports/mxpacket` headers verbatim
into the dedicated kernel tree. Source inputs and SHA-256s are recorded in
`linux-build/packet-overlay.sha256`. No generated kernel patch is the source of
truth: the tracked overlay plus installer reproduces it. Existing errata and
keep-priorities patches are still required/applied. Build user, host, timestamp
and version defaults are fixed and can be overridden with the corresponding
`KBUILD_BUILD_*` environment variables. `Image` remains raw/uncompressed.

`etsoc1-maxion-packet.config` enables the driver built-in and network/IPv4/TUN;
modules, bridge and Ethernet hardware drivers remain disabled. No TUN interface,
address, route, bridge, userspace forwarder or initramfs service is activated.
The original `init` is unchanged.

## Optional native NIC / kernel packet path

The default remains the existing raw fd plus optional userspace `mxp-tun`.
For a separately approved native boot, select **`et_mx_packet.netdev=1`** in
the built-in driver's boot arguments. `et_mx_packet.poll_us=250` is the default
native poll interval; valid values are 50..10000 microseconds. Both parameters
are read-only (0444), with mode fixed at probe: no runtime ownership switch or
automatic fallback to raw/TUN. Native selection without CONFIG_NET fails with
EOPNOTSUPP. The bootstrap token/resource/firmware-identity and initialized-CSPRNG
requirements below remain mandatory, including the trusted producer's fresh
private seed rules. Selecting native mode creates no bootstrap proof.

The verbatim shared `netdev.h` registers `mxp%d`, an ARPHRD_NONE point-to-point
raw-IP interface (IPv4/IPv6 as enabled in the kernel), maximum MTU1500, without
Ethernet framing, hardware/driver checksum or TSO acceleration, or driver GSO
types. Linux registration may add generic software GSO/GRO features; ordinary
stack software segmentation still applies. No DMA is used. The unchanged
default packet build enables IPv4 but not CONFIG_IPV6; IPv6 stack use requires a
separately selected kernel configuration. A shared sleeping
kernel thread is the **only** native transport pump, under the same MMIO mutex
and unchanged v1 core. There is no frontend RX FIFO or concurrent raw delayed
worker in native mode. Attach remains deferred until entropy is ready; fresh
service must validate both states UP before any packet operation.
The helper bounds RX/TX work, queues at most32 TX SKBs, expires locally pending
TX after5 seconds, and retries credits independently of new enqueues. Polling
uses a high-resolution sleep (at least2ms while administratively down), not a
permanent spin or a sleeping `ndo_start_xmit`. These are software timing/bounds,
not silicon performance guarantees or peer-liveness detection.

`/dev/et_mx_packet` remains mode0600, CAP_SYS_ADMIN-gated, and single-open-owner,
but that owner controls GET_INFO/QUIESCE only and may coexist with the netdev.
Native read/write return EBUSY before size checks/usercopy, with cached terminal
errors taking precedence. Native poll reports only terminal ERR/HUP, never raw
packet readiness, and cannot fetch RX or service MMIO. Healthy native GET_INFO
has no READ/WRITE ready bits; identities, raw CSR_TIME and core packet counters
remain available. Closing/reopening the control fd changes neither the mode nor
the session. The raw API semantics described below apply when native mode is off.

Healthy `ip link down` is **nonterminal**: it disables/purges native traffic,
not the shared session, indices or generation. The helper continues bounded
service/credit draining, discarding RX while down; bringing the link back up
does not reattach. In contrast, control-FD QUIESCE, shutdown/remove or a transport
fault is one-way: publish owned-generation quiesce only where permitted, fence
new MMIO under the parent mutex, then join the helper outside that mutex.
Once a frontend fault is latched, teardown skips all core/MMIO calls even if
the core's cached state remains UP; cached diagnostics are preserved.
Remove unregisters/frees the netdev before releasing the parent object/devm
mapping. The stop mutex serializes pointer retirement against repeated QUIESCE;
an existing control fd remains local-only after teardown. No link-up can rearm
a terminally stopped endpoint.

The helper is created and assigned before misc registration exposes control fds.
Registration failure stops/unregisters it before cleanup, including a deferred
or already-attached session. The overlay installer exports `netdev.h` verbatim
alongside the core/ABI headers and records its input SHA-256 in the manifest.
No interface address, route, namespace, NAT, bridge, TUN or daemon is activated
by the build/initramfs. Operators must explicitly configure an isolated,
test-only interface after independent hardware/deployment authorization.
This native path is not covered by the earlier raw/TUN results. Its separate
[October 10 native hardware run](../../../doc/Maxion/MailboxPacketNativeNetdevQualification.md)
qualified bounded IPv4 operation on one board/one guest CPU, including two fresh
boots and explicit fences. It changes neither recovery nor exclusive-memory
gates and does not qualify IPv6, SMP or indefinite operation.

## Optional packet-tools initramfs (no startup activation)

The original two/three-argument `build-initramfs.sh` recipe still packages only
BusyBox and the original init/devices. Explicitly opt in with a fourth argument
(or `PACKET_TOOLS_DIR`), using the tools agent's static guest builds:

```sh
linux/build-initramfs.sh /tmp/mx/dl/bb/usr/bin/busybox \
    /var/lib/shelley/work/mx-packet/guest/out/initramfs-packet.cpio \
    /var/lib/shelley/work/mx-packet/guest/linux-build \
    /var/lib/shelley/work/mx-packet/tools/riscv64
```

Only `mxpctl` and `mxp-tun` are selected, validated as static little-endian
ELF64 RISC-V executables, snapshotted against concurrent rebuilds, and installed
as `/usr/bin/mxpctl` and `/usr/bin/mxp-tun`, mode0755 uid/gid0. The optional
`/usr` and `/usr/bin` directories are root-owned0755. Interpreters, dynamic
library dependencies, host/32-bit/object binaries, malformed files, symlink
inputs and missing/nonexecutable tools are rejected before archive generation.
No glob copies host builds, test shims, bootstrap DTs or seeds. This validates
packaging, not execution on silicon. The optional output has `.manifest` and
`.tools.sha256` sidecars recording the exact selected source inputs/bytes.

Without that input, normal archive entries/content/permissions remain unchanged
and no sidecars are created; unset `PACKET_TOOLS_DIR` for the default recipe.
Do not overwrite the saved baseline. Initramfs timestamps retain the original
builder's behavior; unlike the kernel build, byte-identical cpio rebuilding is
not promised unless timestamps are separately controlled.

Existing init mounts devtmpfs. Built-in `CONFIG_TUN=y` registers the `net/tun`
misc node, making `/dev/net/tun` available through that devtmpfs; the archive
does not add a manual TUN node. Merely having the node/tools never opens a TUN,
creates an interface, assigns an address or starts a daemon. The kernel also
has NET_NS enabled, but a namespace-capable userspace `ip` remains a separate
requirement for the tools README's isolated-network recipe.

The pinned BusyBox's `ip`/`ping`, `unshare -n` and `nsenter -F` were exercised
on Maxion in the isolated hardware run. It does **not** supply `ip netns`,
`ip tuntap` or UDP `nc`; the qualified alternative pins an anonymous namespace
fd and lets `mxp-tun` create its nonpersistent TUN there.
After separately approved raw transport/network qualification, an operator can
check `/bin/busybox --list`, query `/bin/busybox ip link show`,
`/bin/busybox ip addr show`, and `/bin/busybox ip route show`. Only after a
deliberate test-only TUN/address/link setup should an operator use, for example,
`/bin/busybox ping -c 3 192.0.2.1` to the explicitly configured peer. Do not
assume BusyBox implements `ip netns` or `ip tuntap`, add a default route/NAT,
or use these examples as automatic startup or hardware authorization.
The historical 3,733,333-Hz DT made guest time about 2.5x fast. The common DT
now uses the host-validated 9,330,000-Hz value; validate other configurations
against an independent clock before interpreting RTTs/timeouts. Packaging
itself does not calibrate clocks.
See `../packet/README.md` for manual `mxp-tun` usage and bounded operation.

## Bootstrap gating (parent/firmware contract, not a static-DT shortcut)

The original `etsoc1-maxion-linux.dts` contains **no packet node**. The separate
`etsoc1-maxion-packet.dts` adds only the platform resource at physical
`0x30001000`, size4096, compatible `esperanto,maxion-packet-v1`. Both preserve the
original common DT, memory/initrd layout, timebase and PLIC/UART configuration.
The read-only-inspected `et-dev/bin/et-mxlinux` already supports `--dts`, but
currently provides **no trusted initialization handoff**. Merely selecting the
packet tree therefore cannot activate this driver.
The separate tree defaults to `maxcpus=1`; the launcher overrides BOOTARGS, so
any later approved launch must explicitly retain `maxcpus=1`. Do not hotplug
the parked secondary harts during v1 qualification. The normal tree and SMP
kernel configuration are unchanged.

Before resource mapping or any PC-MX read, the driver requires `/chosen`:

* `esperanto,mxpacket-page-initialized` boolean;
* `esperanto,mxpacket-abi = <1>`;
* `esperanto,mxpacket-fw-id = <word0 word1 word2 word3>`, exactly four cells,
  nonzero as a whole, in the shared ABI identity word order.

These properties are a contract with a **trusted boot producer**: firmware must
have initialized every SRAM word/parity and completed initialization before
Maxion release. The producer must freshly obtain the current firmware identity
from the already-safe SP DIR capability; a hardcoded token, old DTB, guessed
zero page, compile-time flag, PAGE_INIT read from an uninitialized candidate
page, or enabled node alone is NOT proof. The firmware identity in the shared
core's read-only attach preflight must match the token before guest publication.
HOST_MAP readiness is separate and negotiated by the shared core; the guest may
wait DOWN after PAGE_INIT while normal host PCI/MSI startup completes.

The parent-approved **handoff producer** obtains the live firmware identity from
the host endpoint's shared GET_INFO while the host is OFFER and the guest is
still DOWN, then generates the fresh chosen handoff before the host-stage
STOP/START. This does not require firmware to rewrite the DT. Base/size are
checked against the canonical discovery constants and the DT resource before
mapping; ABI and identity are checked from chosen metadata. GET_INFO currently
has no separate physical-base/size/queue-ABI fields, so these constants must not
be misrepresented as extra ioctl fields or implemented in a private format.
This component does not activate the producer or perform any hardware access.
The tools agent supplies **LIVE** `mxpctl bootstrap --device PATH --output NEWFILE`
for the parent: it accepts only pristine live host OFFER GET_INFO snapshots,
generates a fresh independent32-byte secret host-CSPRNG seed, and creates a new
private0600 DTS wrapper containing the approved properties and `/chosen/rng-seed`.
No serialized status/old-DT/manual-token input is an alternative live producer.

The pinned Linux6.12.112 `drivers/char/random.c` initializes
`trust_bootloader=true` and supports the early `random.trust_bootloader=on`
command-line parameter; this is **not a Kconfig option**. Its FDT path early
calls `add_bootloader_randomness` and nops the seed property in the initial
guest FDT copy. Crediting the fresh secret seed from this deliberately trusted
host boot producer prevents indefinite guest entropy waiting. The driver still
requires `rng_is_initialized()` before creating a random kernel-owned boot ID:
no gate relaxation, public firmware-ID/nonce seed, deterministic fallback or
guessed time-based identity is introduced.

The LIVE producer's wrapper defaults include
`maxcpus=1 random.trust_bootloader=on`. The launcher replaces BOOTARGS, so the
parent must explicitly retain both in its actual trusted boot arguments; the
ordinary static DTS remains unattested and has no seed. Do not generate such a
DT during packaging/tests here. Seed-bearing DTS/preprocessed-DTS/DTB are
single-use secrets outside repositories, logs and shared evidence, protected by
umask077/0600 outputs, never printed, checked into git or reused after an abort.
FDT nopping does not erase host files, the staged source DT or other copies.
Parent must keep the live producer/pre-stage state comparison/staging sequence
fresh and exclusive, and own secure cleanup. See the producer's README for
its stricter snapshot checks and private-output rules.

The firmware remains the sole whole-page initializer; STOP/START, closing the
fd, unbinding the driver and guest reboot must never reset indices/clear SRAM.
A preexisting guest session is rejected. Recovery is externally coordinated
full-card cold initialization after both endpoints/drains are stopped.
The shared core also checks the firmware-owned terminal FW_FAULT word at0x48.
Once revocation is observed, new attachment fails and the active context stops
without further publications. The flag is not an atomic write fence: cold reset
still requires externally stopping/draining all accessors and outstanding I/O.

`MXP_IOC_GET_INFO` from the shared `uapi.h` returns the same fixed192-byte
structure as the host driver, with states, identities, readiness, cursors,
sequence snapshots and local counters; it never reads MMIO and remains safe
after fault/removal. The guest sets `MXP_INFO_RAW_TIME_VALID` and samples
`get_cycles64()` (RISC-V64 S-mode `CSR_TIME`) into `raw_time`. This is the raw
hardware time counter, not nanoseconds or a guessed calibrated frequency. No
new CLINT mapping, guessed timebase fix, arbitrary register access, reset,
diagnostic SRAM writes or active-ABI overwrite is exposed.

## Userspace contract

The root-only `/dev/et_mx_packet` misc endpoint has mode0600 and additionally
requires CAP_SYS_ADMIN to open. Exactly one open transport owner is allowed;
a second open gets EBUSY. Threads on the one fd are serialized per direction.
The kernel owns the shared session across opens, retaining its identity and RX
queue when an application closes. There is no attach/reset ioctl.

`MXP_IOC_QUIESCE = _IO('M',0x71)` is the shared explicit **one-way local stop**.
It fences new packet operations under the MMIO mutex, drains/publishes core
QUIESCING only if still owning that generation, discards pending local RX,
wakes waiters, drops the MMIO mutex, and synchronously cancels the worker before
returning. A separate stop mutex serializes the entire operation with repeated
QUIESCE, remove and shutdown. No usercopy/read/write mutex can stall this path.
After return there are no further packet-mailbox reads/writes, including from
stale worker callbacks. GET_INFO on that same existing fd remains available
from cached status/identities/counters plus fresh local CSR_TIME; cached peer
state is **not** a fresh observation or proof that the peer is quiescent.

Repeated QUIESCE returns success idempotently, including after teardown on an
existing fd. Valid packet operations after voluntary stop return EPIPE,
POLLERR|POLLHUP; actual removal/shutdown returns ENODEV. New opens cannot resume
the endpoint. No page/index clear, reset, reattach, peer/core/card reset, or
queued-packet delivery guarantee is provided. Closing an fd alone intentionally
does not invoke this ioctl. Finish other userspace endpoint owners first; the
manual `mxpctl quiesce --device PATH` command performs the ioctl and GET_INFO
receipt on the **same** fd before closing it. The parent must quiesce both
endpoints and separately meet ownership/DM STOP/OTA/reset-fencing requirements.
Retain the healthy host fd **before** guest quiesce, then issue host quiesce on
that same retained fd: a new host open after peer shutdown can fail EPIPE;
this operation neither stops Maxion cores nor unbinds host management.

* Write accepts exactly one1..1500-byte packet. Zero is EINVAL, oversized is
  EMSGSIZE. Success means enqueued, not guaranteed delivery after reset.
* Read returns exactly one packet, never truncating. Too-small buffers get
  EMSGSIZE and retain the packet; a userspace-copy failure also retains it.
* Negotiating/not-UP calls return ENOTCONN; nonblocking empty/full calls return
  EAGAIN. Blocking calls sleep interruptibly and release MMIO serialization.
* POLLIN means a locally buffered complete packet; POLLOUT means room for at
  least one minimum-size packet, not necessarily a1500-byte packet.
* Protocol/generation/peer identity faults are terminal: discard old-session
  local RX, EIO and POLLERR|POLLHUP, waking blocked calls. Removal returns ENODEV.
  No heartbeat is invented: an unchanged but halted peer cannot be distinguished
  from an idle peer by ABI v1; identity/state changes are detected fail-stop.

The eight-slot local RX queue is bounded. A polling delayed worker drains RX
and returns credits even when TX is full; a blocked writer never owns that
worker. The polling interval uses existing Linux jiffies and is **not a wall
clock guarantee** while the legacy DT clock calibration is unresolved. No
liveness timeout silently interprets that clock as calibrated.

Read/poll can also fetch **at most one** pending record into an empty local
FIFO after fresh successful validation, without waiting for that worker.
The RX hint is not validation: the unchanged core repeats all generation,
header, CRC/padding and completion checks. Short or failed userspace reads
retain the prefetched packet. An unstable snapshot returns EAGAIN rather than
delivering/dequeuing from cached state, including after usercopy.
Only committed demand RX or existing terminal transitions notify waiters;
failed transient demand attempts must not self-wake poll into a retry loop.
The periodic worker, eight-slot limit and stop/cancellation paths are unchanged.

All page accesses are aligned32-bit `readl`/`writel`, with full `mb()` and safe
same-page immutable-magic readback at the shared core's completion boundaries.
No memcpy to MMIO, byte/64-bit page transactions, DMA allocation, peer atomic,
new IRQ, Minion helper or private ring ABI is used. Hardware ordering remains a
separate qualification gate despite conservative software barriers.

Remove/shutdown fences new core operations under the MMIO mutex, quiesces if
attached, wakes waiters, and synchronously cancels work before devm unmaps.
Open fds retain only the kref-owned local object and cannot issue further MMIO.

## Offline validation

`python3 -B linux/test-dts.py` checks the original and separate packet tree,
including absence of the bootstrap token, original memory/clock layout and
exact S0,M0..S3,M3 PLIC context order. Shared core/model tests belong to
`et-common-libs/tests/mxpacket`. Compile the actual driver and inspect its
RISC-V disassembly; these tests do not authorize or prove hardware access.
`linux/test-packet-frontend.sh` compiles the actual driver source with the real
shared core and a userspace mock kernel/MMIO, using ASan/UBSan. It tests
bootstrap/RNG gating, identity mismatch before publication, permissions,
exclusive owner, packet boundary/short/error/nonblocking semantics, reopen
persistence, full-TX RX progress, blocked-write cancellation, terminal peer
identity fault, and an open fd after removal with all MMIO forbidden.
It additionally checks firmware revocation both before attachment and with
queued RX, including zero additional guest stores through shutdown.
QUIESCE tests use the actual source to check a saturated blocked writer and
blocked reader, queue discard, all four indexes unchanged, poll/wakeup,
owned-generation publication, unowned/revoked-generation no-store behavior,
idempotence, remove/open-fd lifetime, and GET_INFO/CSR_TIME continuity with every
post-quiesce MMIO access forbidden. A held cancellation checks that the MMIO
mutex is released and concurrent QUIESCE/remove cannot return before completion.
The same ASan/UBSan frontend suite also runs native integration with an explicitly
stubbed shared netdev API and the real frontend/core: bootstrap/entropy,
poll bounds and NET-disabled/create failure, pre-publication identity/revocation,
sole-pump/no-raw-worker/FIFO gates, control-only fd semantics/counters, fresh
AGAIN, actual CRC faults, terminal service/result callbacks, registration-failure
cleanup, deferred/attached stop and stale callbacks with all post-stop MMIO
forbidden. Held helper stop/destroy hooks check unlocked MMIO mutex and serialized
QUIESCE/remove/pointer retirement. These shims do not qualify the real helper's
thread/queue/Linux stack; parent-owned shared tests cover those separately.
Raw and native frontend-only fault tests leave the attached core UP, then forbid
every MMIO access through repeated QUIESCE/remove, check helper stop, and verify
unchanged cached core status/diagnostics.
`python3 -B linux/test-packet-overlay.py` runs the actual installer on fresh
synthetic trees, checking byte-verbatim header/driver export, input hashes,
idempotence, exclusion of shims and saved-baseline/version/output-layout gates.
`python3 -B linux/test-initramfs.py` tests the actual optional builder/ELF
validator against real static guest tools, default-recipe compatibility,
archive contents/root permissions, environment/argument opt-in, exclusion of
host/shim files, and rejection of dynamic/wrong-machine/malformed/symlink inputs.
It does not execute guest programs, open TUN/packet devices or produce a live DT.
