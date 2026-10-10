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

### Build/package dependency and offline tests

The implementation uses the **one shared portable core**, not a copied ABI fork.
An in-tree build reads `../et-common-libs/include`; a standalone build may set
`MXP_INCLUDE_DIR` to that include directory. Before exporting only `et-driver`
to another build host, run `make packet-headers`. This exports the five current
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

Commands above are from the repository root. Tests cover absent/invalid
capability and bounds/alias rejection, actual 72-byte management-header layouts,
exclusive/root ownership, whole-frame API, short/EFAULT retention, persistent
reopen, bounded RX, TX-full bidirectional progress, cancellation/fault wakeups,
and open-fd removal lifetime. Mock scheduling does not qualify real kernel
scheduling, MMIO faults, PAT behavior or physical posted-write completion.

For the October 10, 2026 single-card/single-core deployment, API, traffic,
quiesce/recovery and isolated-IP results, see
[hardware qualification](../device-bootloaders/doc/Maxion/MailboxPacketHardwareQualification.md).
Those bounded observations do not establish all-card ordering/atomicity or
authorize concurrent SDK allocation while Maxion Linux uses the same memory.
