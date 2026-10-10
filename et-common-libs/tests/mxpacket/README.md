# Standalone mxpacket verification

Portable code/model tests; no firmware toolchain, Minion/SP ISA, or hardware.
See `../../include/transports/mxpacket/protocol.md` for the complete wire/API
contract. New test sources use (GPL-2.0-only OR BSD-2-Clause).

```sh
make test
make sanitize
# Optional custom artifact location:
make OUT=/tmp/mxpacket-tests test sanitize
```

`test.c` runs:
- 448 aligned cursors x payload lengths1..1500 x BOTH directions =1344000 cases;
  compares full serialized ring against an independent byte/CRC model, checks
  untouched bytes, wrap, padding, short/no-consume reads and returned credits.
- 5018 deterministic handshake schedules: peer service or service+first TX at
  each source I/O/visible-word boundary, across both endpoints in four legal
  phases plus both attach orders. Stable pre-UP nonzero cursors still fault.
  Exhaustive for this bounded single-peer-progress-cut model, not a universal
  hardware-interleaving proof.
- 60000 randomized bidirectional operations against independent bounded FIFOs.
- CRC/header/payload/padding corruption, partial/wrapped publications, malformed
  lengths/indexes/metadata, identity/generation changes and stale-UP rejection.
- firmware terminal revocation, deferred credits, full/empty, shutdown, independent
  sequence wrap, invalid arguments and fixed ioctl layout.
- fake I/O with entirely invisible writes until drain, reverse visibility inside
  each completed batch, and peer service during EVERY intermediate word. Checks
  publication not batched with data, source completion before head/state, and
  caller-buffer copy + order before credit. Includes ACCEPT->UP/head publication
  crossing a state snapshot and generation changes mid-operation.

`crc.c` independently compares core CRC routines with a bitwise oracle using
literal ABI-v1 constants (no shared CRC table/helpers). It covers all 256 byte
values with accumulator basis/complement bits and all 65536 low accumulator
values with varied upper bits, plus 1000000 deterministic arbitrary-state cases.
Buffer tests cover every length0..4096 plus65535..65537, zero/ones/random data,
unaligned inputs and exact allocation ends under ASan. Every bit of records
with payload lengths1,2,3,4,5,17,1500 is flipped to check header/payload/padding
coverage, logical-zero CRC bytes and input immutability. The mailbox corruption
suite additionally flips every bit of a52-byte record (including stored CRC and
padding), both directions, at contiguous/wrapped starts, checking no caller
buffer modification, credit release or sequence consumption.

`concurrency.c` exchanges40000 frames between simultaneously running endpoints
using a C11 atomic word backend. Its C atomics emulate word indivisibility in
normal test memory only; neither core nor real backends use peer AMOs.

`golden.txt` supplies a fixed serialized record and standard CRC32C check vector.
CRC model builds its table from the NON-reflected polynomial; it does not call
core CRC/serialization/ring helpers. Exhaustive arbitrary-cursor injection is a
test-only change AFTER a real zero-index handshake; production attach does not
accept nonzero initial indexes.

ASan+UBSan cover the full CRC, exhaustive and threaded suites, not a reduced sample.
Passing tests establish software invariants, NOT PCIe/NoC ordering or hardware
atomicity. Real mapping, reset fencing, entropy and barrier/readback proof are
still deployment gates.

## Optional Linux native-network frontend

`make OUT=/path/to/new-artifacts netdev` runs `test-netdev.sh`: optimized,
ASan/UBSan and CONFIG_NET=n builds of the **actual** shared `netdev.h`, using
the unchanged core and independent record model. It uses mock Linux APIs and
never loads a module or accesses hardware.

The 31 fixture groups exercise raw-IP envelopes, IPv4/IPv6, whole-MTU and odd
lengths, nonlinear SKBs and checksum-helper dispatch, bounded/FIFO TX, untouched
BUSY ownership, RX despite full TX, credit-only wakeup, administrative down/up,
finite local TX expiry, allocation/backlog drops, stats, real core corruption/
generation faults, terminal cleanup, construction failures and processing
budgets. Controlled scheduling cuts execute the actual pump thread function
and check enqueue/wait races, full-ring sleeping and explicit scheduler yields.

Netpoll is explicitly disabled; no interrupt-recursion qualification is claimed.
Generic stack software GSO/GRO bits are distinct from unsupported driver/
hardware offloads. Linux-core backlog drops are not counted a second time.

The scheduler and locks are deterministic mocks, **not concurrent Linux
waitqueue/RTNL/BH testing or a real kthread join**. Checksum-helper mathematics,
Linux fragment ownership, allocation and the network stack are mocked. The
word-memory backend does not prove PCIe/NoC ordering, physical access safety or
performance. Existing frontend tests separately cover real host/guest control
and raw API integration with the shared helper API stubbed.
