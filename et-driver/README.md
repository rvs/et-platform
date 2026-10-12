## ET-SOC1 PCIe Linux Kernel Driver

The driver registers device files named `/dev/et%d_mgmt` and `/dev/et%d_ops`, one for each enumerated device.

### To install from source:

* You can simply run `make` and `insmod et-soc1.ko`...
* ...or if you make sure to install dkms:
    * `apt install dkms` (Debian, Ubuntu)
    * `dnf install dkms` (Fedora)
    * `apk install akms` (Alpine)
    * `dnf install epel-release && dnf install dkms` (Enterprise Linux based)

and then:
```
make dkms
```
* For Alpine linux
```
make akms
```

### To uninstall:
```
make dkms-remove
```
* For Alpine linux
```
make akms-remove
```

## Experimental PC-MX packet endpoint (off by default)

The same PCI driver can expose `/dev/etN_mx_packet`; it does **not** replace the
PCI binding, management/operations nodes, or their four MSI vectors. The read-only
module parameter `mx_packet=1` requests the endpoint. Keep it unset for normal
operation. Enabling/deploying this prototype still requires the separately
reviewed firmware, card ownership and hardware qualification procedure.

The optional read-only module parameter `mx_packet_bdf` restricts **packet
startup only** to one exact canonical PCI name, including domain and function
(for example `0000:2a:00.0`). Its default empty string preserves the existing
all-eligible-device behavior. Nonempty values are compared byte-for-byte with
`pci_name()`; there is no prefix matching, list syntax, whitespace trimming or
case normalization. Malformed or unknown names match no device and create no
packet endpoints. Excluded devices return before any packet DIR snapshot, RNG,
candidate mapping or endpoint creation, even if their firmware advertises a
valid packet capability. This applies to both raw and native modes.

For a **reviewed future configuration only**, an illustrative module-options
line selecting native mode on one BDF is:

```text
options et-soc1 mx_packet=1 mx_packet_netdev=1 mx_packet_bdf=0000:2a:00.0
```

Replace that illustrative BDF with the independently verified BDF of the
authorized card; a card index or `/dev/etN` number is not a BDF. The selector
alone does not enable packets or bypass any capability/safety gate. It cannot
be changed at runtime. Ordinary PCI binding, management/operations nodes and
MSI behavior remain unchanged on every card. **Module unload still affects all
bound cards; this is not per-card unload or reset isolation.** This option is
not deployment authorization: installation/activation remains blocked until
the required console/recovery and card-ownership checks are verified.

Before mapping, the driver requires the approved, CRC-covered management DIR
capability from `et-common-libs/include/transports/mxpacket/discovery.h`. Old or
feature-disabled firmware advertises no capability and causes **no candidate-page
mapping or reads**, even when the driver parameter is set. Invalid capability,
unready RNG, failed ops discovery, undersized/unassigned BAR, overlapping
IO/host-managed/DMA/P2P region, or mapping failure disables only the packet
endpoint. Ordinary management stays bound.

The allocation is the last 4096 bytes of the unchanged 32-GiB BAR0 aperture,
offset `0x7fffff000`. Mapping is dedicated strict UC (`ioremap_uc`), never WC and
never the generic prefetch-sensitive BAR helper. All driver-managed physical
aliases are excluded, including old installed mappings and static DIR pages.
Startup holds both legacy initialization mutexes through validation and mapping;
the one-shot local reservation also rejects later ops/MM rediscovery coverage. Do not use PCI `resource*`, `resource*_wc`, sysfs mmap,
`/dev/mem`, or another arbitrary BAR-access tool for this transport.

### Packet API and ownership

These packet-byte operations describe the default raw mode.

* Mode `0600`, owner root; open additionally requires `CAP_SYS_ADMIN`. Only one
  active open owner is permitted. Duplicated descriptors may share that owner.
* Each successful `write` enqueues exactly one 1–1500-byte packet. Zero length
  returns `EINVAL`, oversize returns `EMSGSIZE`; enqueue is not a delivery promise.
* Each successful `read` returns exactly one complete packet. Short buffers
  return `EMSGSIZE` without consuming it; failed user copy leaves it queued.
* Empty receive/full transmit returns `EAGAIN` with `O_NONBLOCK`; otherwise waits
  interruptibly. Negotiation returns `ENOTCONN`. Signals cancel blocked calls.
* `poll` supplies `POLLIN` for a locally buffered packet and `POLLOUT` when a
  minimum packet fits (not necessarily 1500 bytes). Fault/stop wakes all waiters
  with `POLLERR|POLLHUP`.
* Shared `MXP_IOC_GET_INFO` in `transports/mxpacket/uapi.h` reports identities,
  states and counters, including while HOST is OFFER before guest attachment.
  Host raw-time fields are zero. It remains a local snapshot after unbind.
* Shared `MXP_IOC_QUIESCE` (`_IO('M', 0x71)`) is an explicit, idempotent,
  one-way **local** maintenance fence. It prevents new packet operations,
  publishes/drains QUIESCING when still owning the generation, wakes blocked
  calls with `EPIPE`, discards local RX, cancels the worker and unmaps before
  returning. All packet MMIO is finished before return; repeated QUIESCE,
  poll and GET_INFO on the existing fd perform no further MMIO.


The kernel owns the session and nonce, not the file descriptor. Closing/reopening
never resets SRAM indices, identities or sequence numbers; the eight-packet
local RX FIFO also survives client reopen. A bounded worker services RX,
handshake and credits independently of transmit fullness and user-copy stalls,
requesting a 2-ms jiffy-based delay (not a precise 2-ms period).
Read/poll can additionally fetch **one** pending record into an empty local
FIFO after fresh successful validation. The unchanged core repeats every
generation/header/CRC check and completion barrier before accepting it.
This is prefetch, not userspace delivery: short/failed reads retain that packet.
Transient failed demand attempts do not self-wake poll; the unchanged worker
supplies future retry/credit progress. No busy loop, timer or ABI was added.
Only aligned `ioread32`/`iowrite32` touch the page. Full barriers and immutable
same-page readback are used for publication completion; real PCIe/NoC ordering
still needs silicon evidence, not just these software tests.

Peer/firmware identity change, corruption or firmware revocation is terminal
(`EIO`); peer quiescence is terminal (`EPIPE`). Planned card-reset requests
quiesce before the command. AER/removal stops and cancels work before unmapping,
without touching potentially dead MMIO; an open fd retains its own object and
then returns an error. Driver reinitialization does not reattach packets.
Recovery requires coordinated cold firmware/card initialization and driver
re-probe, not merely reopening or reloading the module. A silently stopped peer
with unchanged SRAM is not detectable in v1 (there is no heartbeat/timeout).

### Explicit maintenance shutdown

Closing the owner fd is **not** a shutdown: kernel workers/session survive
close. The operator must issue `ioctl(fd, MXP_IOC_QUIESCE, 0)` on **both packet
endpoints** before relying on transport quiescence for stopping Linux/OTA.
This ioctl does not stop Linux, reset a peer/core/card, alter the PCI binding,
turn off management/MSI, clear SRAM or reset head/tail/sequence/session words.
Normal management remains available for the separate maintenance procedure.

QUIESCE success means the local MMIO/worker fence is complete, **not** delivery
of pending packets or proof that the peer is stopped. Queued SRAM TX records
remain untouched; local buffered RX is discarded. Historical GET_INFO packet
counters describe core enqueue/receive, not successful userspace delivery; they
are not decremented. After shutdown no receive/transmit bytes are available.
Healthy shutdown reports local QUIESCING with fault_reason0; a lost/revoked
initialization preserves the actual FAULT/reason without writing that page.
Poll and GET_INFO readiness indicate terminal HUP/error (new I/O returns an
error). GET_INFO's peer-state/identity/counters after the fence are cached last
snapshots, not fresh peer observations. The 192-byte shared structure is unchanged.

Do not re-open to rearm: quiescence is permanent for this binding/session and
GET_INFO remains available only on an already-open fd. Recovery is the existing
coordinated cold firmware/card reset + driver re-probe. The ioctl itself performs
no reset or reattachment and does not authorize hardware maintenance.

### Experimental native IP netdev (opt-in)

Read-only module parameters `mx_packet=1 mx_packet_netdev=1` select a native
`etmx%d` interface instead of raw packet-byte I/O for that binding. The existing
firmware-capability, RNG, discovery, strict-UC mapping and alias-exclusion gates
still apply; `mx_packet_netdev` alone does nothing. Mode cannot change at runtime.
`mx_packet_poll_us` selects the native helper's requested microsecond polling
interval (default 250, accepted range 50–10000); it does not alter raw-mode
scheduling. A kernel without networking support cannot create this endpoint.

This is an **experimental implementation**. The October 10, 2026
[native hardware run](../device-bootloaders/doc/Maxion/MailboxPacketNativeNetdevQualification.md)
records bounded single-board/single-guest-CPU IPv4 results and substantial
idle-poll CPU cost, not general performance or production guarantees. The shared helper
provides a point-to-point `ARPHRD_NONE` IPv4/IPv6 interface with no Ethernet
headers and an MTU ceiling of 1500. Hardware offloads are not advertised;
generic Linux software GSO/GRO features may still appear. Netpoll is unsupported.
It pumps the unchanged shared core directly under the same MMIO mutex, using
bounded work, one bounded SKB queue and a sleeping kernel thread. The raw RX
FIFO and delayed worker do not participate. Configure addresses/routes separately
on both endpoints; no native
interface is automatically enabled or deployed by this change.

The root-only, `CAP_SYS_ADMIN`, exclusive misc fd remains a **control fd** for
`GET_INFO` and `QUIESCE` and may coexist with the netdev. Native-mode raw
`read`/`write` return `EBUSY` without copying packet bytes or accessing MMIO;
a cached terminal fault/stop error takes precedence, including for zero-length
or oversized requests. `poll` is also cached-only: it reports terminal errors,
never raw read/write readiness, MMIO validation or demand RX. The native pump
diagnoses new faults and wakes control waiters. `GET_INFO` retains its explicit
diagnostic refresh, identities and core enqueue/receive counters, but has no raw
ready bits. Do not run the raw userspace packet bridge in native mode.

Healthy `ip link down` only disables/purges native traffic; it does not quiesce
or reset the core session. Closing the control fd is likewise not shutdown.
Explicit `QUIESCE` remains the one-way local maintenance fence: publish
quiescence while the mapping is live, stop/join the native pump, then unmap.
AER/removal fences the pump without touching potentially dead MMIO; removal
unregisters the interface before dropping the parent reference. Neither native
link reopening nor control-fd reopening can rearm a terminally stopped session.
The existing coordinated cold recovery and both-endpoint maintenance rules
still apply. No native hardware qualification is claimed by the historical raw
deployment observations below.

The initial local Linux 6.8 build was not a production-host artifact.
The subsequent hardware run built/loaded the exact
`5.15.140-release-94a7f6a-81353a4` module on the host and installed the tested
binary **default off**, preserving the former binary. GCC9.4 versus the kernel's
GCC11.4 warning is recorded. DKMS source registration was not updated; future
managed rebuilds require matching reviewed sources/headers. Other kernels/
boards still require their own build and qualification.

### Build/package dependency and offline tests

The implementation uses the **one shared portable core**, not a copied ABI fork.
An in-tree build reads `../et-common-libs/include`; a standalone build may set
`MXP_INCLUDE_DIR` to that include directory. Before exporting only `et-driver`
to another build host, run `make packet-headers`. This exports the six current
shared headers verbatim under ignored `include/transports/mxpacket/`; DKMS/AKMS
targets do this automatically before packaging. `MXP_HEADER_SOURCE` can specify
an alternative authoritative `mxpacket` directory. Export again after changing
the core; do not edit generated copies.

Offline frontend tests compile the actual driver source plus the real core with
mock kernel/MMIO hooks (no PCI device or module insertion):

```
et-driver/tests/test-packet-host.sh /path/to/offline-output
cc -std=c99 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
  -Iet-driver -Iet-common-libs/include et-driver/tests/packet_discovery_test.c \
  -o /path/to/offline-output/discovery-test
/path/to/offline-output/discovery-test
```

The host frontend runner covers mock kernel versions 5.15, 6.8, 6.11, 6.12 and
7.0, with only the appropriate unaligned header usable (the upstream header
move was in 6.12). It also checks that raw and native control opens disable
seek/positional-I/O modes and have no seek callback. These are frontend contract
tests, not actual kernel builds or VFS syscall tests; target kernels still need
their own build and qualification.

Commands above are from the repository root. Tests cover absent/invalid
capability and bounds/alias rejection, actual 72-byte management-header layouts,
exclusive/root ownership, whole-frame API, short/EFAULT retention, persistent
reopen, bounded RX, TX-full bidirectional progress, cancellation/fault wakeups,
and open-fd removal lifetime. Native integration additionally covers parameter
and discovery gates, create/register failure cleanup, control-only isolation,
real-core transfer/diagnostics, fresh validation, pump fencing, and concurrent
control QUIESCE vs unregister. These frontend tests use a contract stub for the
shared netdev API; they do **not** test actual Linux SKBs, helper queues/expiry,
native thread scheduling or networking. Mock scheduling does not qualify real kernel
scheduling, MMIO faults, PAT behavior or physical posted-write completion.

For the October 10, 2026 single-card/single-core deployment, API, traffic,
quiesce/recovery and isolated-IP results, see
[hardware qualification](../device-bootloaders/doc/Maxion/MailboxPacketHardwareQualification.md).
Those bounded observations do not establish all-card ordering/atomicity or
authorize concurrent SDK allocation while Maxion Linux uses the same memory.
