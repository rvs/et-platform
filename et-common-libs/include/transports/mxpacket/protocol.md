# MX packet ABI v1 — wire, backend and lifecycle contract

Authoritative constants: [abi.h](abi.h); portable types/backends: [api.h](api.h);
header-only implementation: [core.h](core.h); CRC-covered discovery constants:
[discovery.h](discovery.h); Linux status ioctl: [uapi.h](uapi.h).
Standalone tests are in `et-common-libs/tests/mxpacket/`. Source/license:
(GPL-2.0-only OR BSD-2-Clause) for all new shared headers.

This ABI is implemented and software-model tested, **not hardware qualified**.
Mapping enable remains opt-in and externally gated. All offsets are page-relative;
core.h has no physical address, BAR, kernel scheduling, or ISA dependencies.

## Bootstrap, ownership, and byte order

The mapping owner MUST first establish support through a trusted, safe,
out-of-page firmware capability. Neither an enabled DT node nor a mailbox word
is sufficient permission to access the page. That capability must establish
full-page parity-valid initialization for THIS firmware boot and the selected
4096-byte non-WC/device mapping. Host ordinary PCI memory/MSI startup precedes
waiting for mailbox mapping readiness. Guest boot release precedes neither the
firmware initialization nor its completion. Allocation/discovery gating remains
firmware/host/parent review work; this ABI allocates no BAR, DIR bits or physical
address.

Firmware is the sole full-page initializer. Before releasing guest or exposing
host readiness, it writes all 1024 aligned words (including ring storage and
reserved words), then installs immutable metadata and a nonzero fresh 128-bit
firmware initialization identity, drains, writes PAGE_INITIALIZED, drains, and
only then advertises external readiness. That identity MUST distinguish each
page initialization; a constant, retained stale identity or reset-to-zero boot
counter is not adequate. The one-boot operator interlock supplies a freshly
host-CSPRNG-generated 128-bit nonce, retained only after its current challenge
is confirmed. Firmware freezes that nonce as the initialization ID. Missing,
zero or unconfirmed identity fails closed; there is no timer/counter fallback.
The nonce is public identity, not a secret or authentication credential.
Freshness and nonreuse are trusted-operator requirements: firmware cannot prove
the operator's entropy provenance or compare against every previous boot.
The arm token's hex pairs denote bytes in text order. For example, the
**test-only** token `0123456789abcdeffedcba9876543210` becomes numeric identity
words `67452301 efcdab89 98badcfe 10325476`; serializing those words LE32
reproduces the original 16 token bytes. Leading zero bytes are retained. This
public ID must never be reused as the guest's separate secret RNG seed.
Never clear an active page. Firmware
restart, host driver loss/reprobe and guest reboot are fail-stop v1 events:
recover by externally coordinated cold card/firmware reset after all accessors
and outstanding writes are stopped/drained. No transparent session restart.

All wire words are little endian. `read32` returns a host-order numeric value
for the four little-endian wire bytes; `write32` serializes the value likewise.
Linux backends use appropriate LE 32-bit I/O accessors, not raw memcpy.
Serialization extracts/assembles bytes by shifts, not host-memory casts.
Identities are arrays of four numeric words, serialized in ascending word order.
C struct layout, packing, native endianness and 64-bit stores are not ABI.

Every word has exactly one operational writer:

| Bytes / offset | Meaning | Writer after initialization |
|---|---|---|
| 000..03f | Immutable constants / firmware ID | none |
| 040 | PAGE_FLAGS = 1 | firmware, once before readiness |
| 044 | HOST_MAP = 0 then 1 | host, once after validated mapping |
| 048 | FW_FAULT: 0 then terminal nonzero | firmware |
| 04c..07f | reserved zero | none |
| 080 | HOST_STATE | host |
| 084..093 | host nonce, four words | host, before OFFER only |
| 094..0a3 | acknowledged guest boot ID | host, before UP only |
| 0a4 | H2G head | host |
| 0a8 | G2H tail | host |
| 0ac | host fault reason | host |
| 0b0..0bf | reserved zero | none |
| 0c0 | GUEST_STATE | guest |
| 0c4..0d3 | guest boot ID, four words | guest, before ACCEPT only |
| 0d4..0e3 | acknowledged host nonce | guest, before ACCEPT only |
| 0e4 | G2H head | guest |
| 0e8 | H2G tail | guest |
| 0ec | guest fault reason | guest |
| 0f0..1ff | reserved zero | none |
| 200..8ff | H2G records | host |
| 900..fff | G2H records | guest |

Immutable words 000..03f are respectively: magic MXP1, ABI=1, page=4096,
metadata=512, ring=1792, header=32, max payload=1500, features=CRC32C(1), four
firmware-ID words, H2G base=512, G2H base=2304, gap=4, reserved=0. v1 accepts
EXACT values, no unknown flags/features and no nonzero reserved words.
Firmware initially zeros every endpoint-owned word; only that initial phase is
an ownership exception. No peer AMOs, shared locks or whole-control-block stores.
Diagnostics are local, not extra shared writable counters.

## Backend completion contract

Callbacks in `api.h` are mandatory. `order(cookie)` is a full device-I/O AND
ordinary-local-memory barrier (not merely smp acquire/release).
`drain(cookie)` orders/completes ALL earlier mailbox writes at peer-visible SRAM
and orders subsequent accesses; implement conservatively with full I/O barriers
and safe same-mailbox readback, e.g. immutable MAGIC. No callback probes an
unmapped window. Accesses are word aligned and contained in [0,4096).

Every publication follows `data/metadata writes -> drain -> scalar publication
write -> drain`. Consumer credit follows `read/copy/verify -> order -> tail
write -> drain`. Observing a publication uses `read scalar -> order -> data
reads`. Multiword identity observation uses `state -> order -> identity fields
-> order -> state again`; unequal states mean retry without using the fields.
Fields protected by state never change after their publication. Old-state reads do NOT validate fields being staged for a future publication:
ignore host guest-ACK until host UP, and guest ID/ACK until guest ACCEPT.
Cursor reads are also bracketed by peer-state reads: ACCEPT->UP plus a newly
published head after an earlier ACCEPT sample yields AGAIN, not a false fault.
State transitions
are monotonic and never reset in a page lifetime: a state cannot ABA. A peer may
advance while being sampled; bounded service returns AGAIN rather than spinning.
Hardware evidence that the chosen barriers/readback provide these semantics is
still a deployment gate. Offline tests prove callback placement only.

Callbacks have no failure return. Platform teardown MUST serialize with all
core calls and fence accesses before the mapping becomes inaccessible. Hardware
fault/removal handling is outside the portable core; never call service on an
already invalid mapping. All API operations on one context are externally
serialized (one kernel lock/worker), including the two directions and shutdown.

## Session protocol and stale-state rejection

One context lives in each kernel/device owner, not in a file descriptor. Closing
or reopening a userspace fd cannot attach, change identity, clear indexes, or
reset any state. Attach has a read-only preflight before any publication:
validate trusted bootstrap, exact immutable metadata twice across ordering,
nonzero firmware identity, PAGE_FLAGS=1, all reserved zeros, four indexes zero,
fault words zero, valid initial identities/states below. Failed preflight never
rewrites possibly live endpoint-owned words; its local result is terminal fault.
A second attachment is not a way to resume or steal a prior session.

1. HOST attach requires HOST_MAP=0, host=DOWN, guest=DOWN, both endpoint
   identities/acks zero. Its caller supplies a nonzero unpredictable 128-bit
   nonce from the kernel CSPRNG, never reused across attempts. Host sets
   HOST_MAP=1 and drains, writes nonce and drains, publishes OFFER and drains.
2. GUEST attach requires its own state=DOWN, own ID/ack zero, host either DOWN
   or OFFER. With host DOWN it tolerates HOST_MAP 0 or 1 and host nonce still
   being staged, but host guest-ack remains zero. With OFFER it requires
   HOST_MAP=1 and a stable nonzero nonce, host guest-ack zero. Its caller
   supplies a nonzero fresh 128-bit guest boot identity, retained by the kernel
   context (not a userspace process). While DOWN the guest writes nothing.
3. GUEST service sees stable host OFFER and mapping-ready, captures host nonce,
   writes boot identity plus exact host-nonce ACK, drains, publishes ACCEPT,
   drains. It does not publish any indexes.
4. HOST service sees stable guest ACCEPT, verifies guest's host ACK equals its
   own nonce and guest boot ID is nonzero, captures guest ID, writes that exact
   guest ACK, drains, publishes host UP, drains.
5. GUEST service sees stable host UP, verifies host nonce unchanged and guest
   ACK equals its local boot ID, publishes guest UP, drains.
6. HOST sees guest UP and verifies guest ID/host ACK unchanged. Traffic is
   enabled only when BOTH local and peer states are UP with matching identities.

Legal normal host transitions: DOWN->OFFER->UP; guest:
DOWN->ACCEPT->UP. Either participating endpoint may move to QUIESCING or FAULT;
these are terminal. No ACCEPT on host, no OFFER on guest, no regression and no
jump bypassing the ACKs. In particular guest attachment seeing a preexisting UP
and host attachment seeing a preexisting OFFER/UP both reject stale state.
An attached guest waiting DOWN may see host transition directly to OFFER, but
cannot legitimately first observe host UP (host needed this guest's ACCEPT).
During concurrent publication, attach/service retries inconsistent snapshots,
never interprets in-flight multiword values as published identities.

Service validates immutable metadata/PAGE_FLAGS, frozen identities once
published, role-valid/monotonic peer state, HOST_MAP after OFFER, bounded indexes,
and its own shared words against local expected values. Unexpected reboot,
firmware ID/header change, identity change, index corruption or peer FAULT
latches local FAULT: refuse all further traffic, wake error/hangup waiters, and
never reattach. If firmware identity/header changed, do NOT write the new page:
keep fault local, since ownership of that generation is no longer proven.
Otherwise publish the local fault reason before FAULT using the same drain
rules. A peer QUIESCING stops traffic and causes local QUIESCING; it is not a
new negotiation. QUIESCING drains already issued writes but does not guarantee
delivery of queued records. No core call resets head/tail, including shutdown.
V1 promises no liveness timeout internally; drivers can call shutdown/fault on
bounded timeout, cancellation or removal. UP without progress cannot by itself
prove a reboot; there is no heartbeat or transparent peer-loss detection.

## Records and ring invariants

Each direction has independent bounded byte cursors modulo 1792, aligned to 4.
Validate each index <1792 and divisible by four BEFORE any arithmetic/access.
`used = (head + 1792 - tail) % 1792`, `free = 1788 - used`;
used >1788 is a protocol fault. Never use a power-of-two mask or free-running
byte counters. Successful send reserves the entire record, writes every word
including padding across wrap, drains, then publishes the new head exactly once
and drains. Full returns AGAIN without writes. Consumer copies/verifies before
returning credit. Four unused bytes distinguish empty from full. No wrap marker.

Eight 32-bit header words (32 bytes):

| Word | Encoding |
|---|---|
| 0 | RECORD_MAGIC = 0x3152584d (wire bytes MXR1) |
| 1 | bits 0..15 payload length 1..1500; 16..23 type=1; 24..31 version=1 |
| 2 | sequence, initially 0, increment modulo 2^32 per successful packet |
| 3 | mandatory CRC32C |
| 4..7 | host's 128-bit session nonce |

Record bytes = `32 + ((length + 3) & ~3)`, maximum1532. Payload is opaque
bytes; tail padding is zero and checked. CRC32C is reflected Castagnoli polynomial
0x82f63b78, init0xffffffff, xorout0xffffffff; byte stream is ALL serialized header
bytes (CRC word treated as four zeros), then payload then zero padding.
Check vector ASCII `123456789` -> 0xe3069283. CRC is integrity, not authentication.
Header validates exact magic/type/version/nonce/expected sequence, length, full
record availability and bounds before payload reads. Sequence is separate from
cursor and wraps through 0xffffffff->0. CRC/padding failures fault without
releasing tail; no attempt to resynchronize or skip damaged records.

Zero published bytes means empty/AGAIN. Nonzero used <32, or a header claiming
more published bytes than available, means malformed/partial publication and
FAULT, not a transient retry: heads publish only complete records. If state
changes mid-copy, copied bytes MUST NOT be delivered and tail MUST NOT be
released. Core validates again immediately before its final publication/delivery;
no promise can cover a remote crash after the final check. Enqueued != delivered.

## Frozen portable API shape

`core.h` includes `api.h` and defines the stack/embedded `struct mxp` context
(including bounded record scratch storage, expected publications and local
counters). Functions are `static inline`, allocate no memory and do not sleep. Treat the
context as opaque; payload/output buffers must not alias context storage:

```c
int mxp_attach(struct mxp *p, const struct mxp_ops *ops, void *cookie,
               enum mxp_role role, const struct mxp_id *local_identity);
int mxp_service(struct mxp *p);
int mxp_send(struct mxp *p, const void *payload, mxp_u32 length);
int mxp_recv(struct mxp *p, void *payload, mxp_u32 capacity,
             mxp_u32 *length);
mxp_u32 mxp_readiness(struct mxp *p, mxp_u32 next_tx_length);
void mxp_get_status(const struct mxp *p, struct mxp_status *out);
void mxp_get_diag(const struct mxp *p, struct mxp_diag *out);
int mxp_shutdown(struct mxp *p);
```

Attach's successful result means context accepted, NOT session UP; drivers must
already have verified external readiness and serialized exclusive attachment.
Host local_identity is its nonce; guest local_identity is its boot identity.
Service does a bounded handshake/validation step, returning OK if UP, NOT_UP if
still negotiating, AGAIN for an inconsistent concurrent snapshot, FAULTED for a
latched fault. API argument errors return INVALID without changing state.
Send and receive invoke service/validation, require both UP and do not block.
Invalid send length (0 or >1500) returns INVALID with no publication. Send OK
means exactly one packet enqueued. Receive output length is zero on empty,
NOT_UP or fault; on SHORT it reports the structurally valid required length and
leaves tail/sequence unchanged. SHORT does not assert payload CRC validity;
a sufficiently large later read must still verify it. No silent truncation.
NULL destination with capacity0 may query the required length via SHORT.
A recv failure never makes partial payload available: scratch-copy and check
before caller-buffer copy. Integrity/state faults discard scratch, not credit.

Readiness services the context; returns READ for a complete structurally valid
next record, WRITE if the requested valid length fits free space and both peers
are UP, ERROR|HUP on local/peer fault, HUP on quiescing, otherwise zero. CRC is
checked on receive, not in poll. Drivers use length1 for generic POLLOUT (some
packet fits, not necessarily1500), and reevaluate for the actual write. Status
and diagnostics copy local snapshots only, no MMIO; call service first for a
fresh view. SHORT/AGAIN must not corrupt a queued packet or consume sequence.
Shutdown stops new operations, orders/drains outstanding local writes, publishes
QUIESCING if still owning this generation; it never waits for a peer and never
clears SRAM. Core contains no fd or local packet queue; drivers discard/wake
bounded per-session local queues and cancelled blocking calls themselves.

Result to Linux errno proposal: AGAIN->EAGAIN, SHORT->EMSGSIZE,
NOT_UP->ENOTCONN, INVALID->EINVAL, FAULTED->EIO; removal->ENODEV and cancellation
are driver decisions. Fault/hangup wake blocked reads/writes/poll. Drivers must
keep servicing RX/credits while TX is full; no worker may block on its own TX.

## Explicit Linux local quiesce

`MXP_IOC_QUIESCE = _IO('M', 0x71)` is the shared, argument-free, one-way local
quiesce ioctl. It is additive: the wire ABI, `MXP_IOC_GET_INFO`, and192-byte
`struct mxp_info` are unchanged. Closing/reopening a packet fd intentionally
leaves the kernel-owned session and packet worker running; **close is not a
quiesce operation**. Operators must explicitly quiesce packet MMIO before a
coordinated STOP/OTA workflow while leaving the management driver bound.

The frontend serializes quiesce with all core/MMIO calls, prevents new packet
operations and worker requeue, invokes `mxp_shutdown()` while the live generation
is still safely accessible, wakes blocked callers, and synchronously stops its
packet worker before returning. For a live generation, shutdown orders/drains
already issued local mailbox writes and publishes local QUIESCING. An already
faulted/revoked/removed endpoint uses its terminal/fenced cleanup path: never
attempt MMIO into an inaccessible mapping merely to report quiescence.

Completed local quiesce is idempotent and terminal for that endpoint instance.
Repeated QUIESCE calls do not resume the worker or perform further mailbox MMIO.
After frontend completion, packet reads/writes/poll/status paths cannot restart
mailbox service, access either ring, or publish any shared word. There is no
page/index clear, reset, new nonce, reattach, renegotiation, or reopen-based
recovery. `MXP_IOC_GET_INFO` remains available on an existing fd using local
cached status/identity/counter snapshots only, without calling mailbox service;
its peer state is the last observation, not a fresh peer-quiescence proof.

QUIESCE guarantees local frontend completion, **not queued-packet delivery,
peer quiescence, or peer acknowledgement**. Enqueued/shared-ring and local RX
packets may be abandoned under the driver's terminal-queue policy; shutdown does
not reset or consume shared indexes to dispose of them. It does not stop Maxion
cores, revoke firmware state, unbind management, or authorize STOP/OTA/reset.
The operator must still independently coordinate the peer and satisfy all
firmware, ownership, reset/drain and maintenance gates. V1 recovery remains the
externally coordinated cold initialization path, not this ioctl.

## Qualification gates / test evidence

Deployment gates: a fresh trusted-operator initialization identity, trusted out-of-page
readiness/discovery, and qualified mapping. Parent review: state/offset ownership,
API shape, CRC coverage, and proof assumptions for order/drain. No capability ABI
constants are selected unilaterally. Implemented core + independent
model tests cover all448 aligned starts x all1500 lengths x both directions
(1344000 cases), wrapped headers/payloads, zero padding, short reads, partial
records, corruption, indexes/metadata, delayed writes/publications/credits,
bidirectional/full pressure, stale UP, generation/identity changes, shutdown,
and sequence wrap. 5018 deterministic handshake boundary schedules cover each modeled source
I/O/visible-word cut across both roles/four phases and both attach orders, with
peer progress alone or peer progress plus first TX. Stable pre-UP nonzero indexes
still fault. This bounded schedule model does not exhaust hardware interleavings.
A separate simultaneous two-thread word backend exchanges
40000 frames. Full tests and ASan+UBSan pass. These do not qualify physical
ordering. Run `make test sanitize` in the standalone test directory; outputs may be
redirected to a local evidence directory. Independent
review found an ACCEPT/UP cursor-snapshot race, now fixed and regression-tested;
no known software-correctness blocker remains. Mapping, entropy, reset fencing,
word atomicity and real barrier/drain proof remain deployment gates.

## Approved update — firmware revocation / discovery / shared Linux UAPI

`MXP_M_FW_FAULT` at0x048 is firmware-owned, initially0. Any nonzero value is
terminal revocation: attach and service refuse it and never clear it. Reserved
zero checks now start at0x04c. Firmware writes no peer states and never clears
PAGE_FLAGS to revoke an active session. Firmware initialization identity comes
from the fresh host-CSPRNG nonce accepted by the physical one-boot interlock;
the timer challenge is not its entropy source. The mailbox feature requires no
Vault TRNG or crypto DMA, including on development boards that skip Vault.
Pre-guest hello STOP with entirely unclaimed guest words and host
DOWN/OFFER need not poison the page; any guest claim/UP requires terminal
revocation before core reset when already observed, and a post-stop recheck
must revoke late claims. No snapshot permits clearing or rearming an old page;
incoming-write ordering and reset fencing remain firmware qualification gates.

Canonical discovery constants are now shared `mxpacket/discovery.h` (same
ET_PACKET_CAP_* names as host proposal). Descriptor type8, 64 bytes extends DIR
352->416 and is covered by existing DIR CRC. Prefix is LE u16 attributes_size,
u8 type, u8 bar, u32 access, u64 bar_offset, u64 bar_size, u64 dev_address.
Extension is four u32 magic/version/flags/iATU, then FW-ID[4]. No private CRC or
reserved DIR flag repurposing. This is separate from the address-free core.

Both Linux endpoints and tools must include `mxpacket/uapi.h`: struct mxp_info
is192 bytes, aligned u64 counters/raw_time, version1, size192, reserved output0.
`MXP_IOC_GET_INFO = _IOR('M',0x70,struct mxp_info)` is the shared status ioctl;
`MXP_IOC_QUIESCE = _IO('M',0x71)` is the additive one-way local quiesce ioctl.
GET_INFO works during OFFER/negotiation. Host returns raw_time0/validflag0; guest
may return a CSR_TIME sample and MXP_INFO_RAW_TIME_VALID. No host TSC or new
CLINT mapping. No pointer-bearing fields or compat translation needed. Role,
states, fault/ready fields and all three128bit IDs plus counters use shared ABI.
All newly shared headers now carry (GPL-2.0-only OR BSD-2-Clause).
