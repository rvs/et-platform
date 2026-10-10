# Offline-built one-packet API checker; parent alone operates hardware

Read before design: et-driver/README.md, guest linux/PacketDriver.md, shared
uapi.h, api.h/abi.h, and the actual host/guest read/write/poll/GET_INFO paths.
Repository remained clean on branch maxion at
`e9495ecd9febd0522b78ba0dae2d4c70899db266`; nothing committed or edited there.
Everything produced here is local/offline. No SSH, UART, physical endpoint,
network/TUN, raw MMIO, reset, QUIESCE, module operation, deployment or live
status query was performed. Hardware qualification has NOT been performed.

## Deliverables

* `mxp-api-check.c`: 306-line production source; only shared-header dependency,
  no production shim/backend/environment input. Normal Linux libc calls.
* `x86_64/mxp-api-check`, `riscv64/mxp-api-check`: static ELF64 little-endian EXEC,
  no interpreter or dynamic section. RISC-V follows existing tools' local
  riscv64-linux-gnu-gcc pattern (RVC, double-float ABI).
* `build.sh`: explicit local build, -O2 -g -std=c11 -Wall -Wextra -Werror
  -Wformat=2 -Wshadow -Wconversion -static for both existing compilers.
* `headers/`: verbatim audit snapshots, NOT a new/private ABI. Builds read the
  authoritative repository include directory, like the existing tools.
* `SHA256SUMS`, `provenance.txt`, `build.log`, `offline-tests/`.

## Parent-only manual plan (not executed here)

Run the checker once on the endpoint under test. On its opposite endpoint,
first start the **ordinary** `mxpctl echo --device EXPLICIT_PEER_PATH --count 1
--timeout-ms 60000`. Do not use --timer; no extra count is necessary/authorized.
Stop/completely finish preceding tests and owners first; no other packet
traffic, no queued RX at either endpoint, no concurrent reset/maintenance.
Only the checker owns the tested endpoint; echo owns only the opposite one.
Run the reverse direction separately after the first checker AND echo have
both finished successfully. Do not run two checkers opposite each other.

Example checker argv (substitute the independently verified device pathname):

    mxp-api-check --device /explicit/host/device --role host --timeout-ms 30000
    mxp-api-check --device /dev/et_mx_packet --role guest --timeout-ms 30000

Arguments are deliberately fixed-order and mandatory. Absolute device path,
no final symlink (O_NOFOLLOW), character-device fstat, expected role, UP/UP,
nonzero firmware/host/guest identities, known flags/readiness, zero reserved
slots and zero faults are required. The reopened inode/dev/rdev and all three
identities must match. Opening still requires the driver's normal root/capability
and exclusive-owner gates. There is no default path, automatic peer startup,
help-success bypass, reset, QUIESCE, recovery or deployment action.

Sequence:
1. Anonymous 1500-byte PROT_NONE mmap, before any packet operation.
2. GET_INFO healthy preflight; no READ readiness, no ring rx_used, no POLLIN.
3. Independent second ordinary open must return EBUSY.
4. Write a valid pointer with length 0 => EINVAL; write 1501 valid bytes =>
   EMSGSIZE. Snapshot verifies no TX/RX packets/bytes/sequence change or input.
5. Exactly one successful 1500-byte enqueue. Every byte is `(i*73+19)&255`,
   matching the prior Python short-read probe. EAGAIN retries are bounded and
   throttled (POLLOUT promises minimum space, not MTU capacity).
6. Wait for POLLIN; require exactly +1 TX/RX packets, +1500 TX/RX bytes,
   +1 TX/RX sequence (u32 wrap handled), same identities, buffered READ ready.
7. Read 1499 => EMSGSIZE; same accounting and READ/POLLIN retained.
8. Read 1500 into anonymous PROT_NONE => EFAULT; same retention checks.
   No userspace dereference, signal handler, userfaultfd or address-race trick.
9. Close/reopen normally; same node, identities, accounting and READ/POLLIN.
10. Read 1500 normally; exact length and full binary content must match.
    Final healthy snapshot retains core accounting but shows no local/ring
    input and no POLLIN. Close/unmap; only then emit ok:true + exit0.

One stdout JSON receipt on success or failure. Only `ok:true` AND exit0 is PASS.
Gate mask bits: 1 second-open, 2 TX bounds, 4 short retention, 8 EFAULT retention,
16 reopen retention; success requires 31, checked=1, successful_valid_writes=1,
and all seven named snapshots. A failure receipt can contain partial results;
never interpret checked=1 or a partial gate mask as success. Receipt numbers
are exact decimal u64; consumers must avoid JavaScript 53-bit truncation.

Failure closes the descriptor only; the kernel session/queues survive. An
already-enqueued packet or echo may still be pending after failure. Parent must
STOP and inspect/review; DO NOT retry blindly, drain unrelated input, increase
peer count, reset or invoke QUIESCE automatically. Node/identity/traffic races
cannot be excluded solely by snapshots: quiet/exclusive operator coordination
is a precondition. Successful writes are enqueue evidence, not reset-safe delivery.

## ABI/counter review

The sole ioctl is MXP_IOC_GET_INFO from the existing shared header. It is a
192-byte OUTPUT-ONLY structure, memset first; no input version/size header or
private ioctl encoding is invented. Compile-time assertions pin size and key
offsets: raw_time96, tx_packets104, rx_packets112, rx_short152, reserved168.
Host flags/raw_time must be zero; guest requires RAW_TIME_VALID. Guest raw ticks
are not interpreted as nanoseconds, calibration or external timing evidence.

Kernel workers increment core rx_packets/bytes/sequence when transferring
SRAM packets into the local FIFO, BEFORE userspace read. Successful full read
must not add a second receive; short/EFAULT/reopen must not change those totals.
Frontend short reads do NOT increment core rx_short: both current drivers drain
using full-size kernel buffers. Checker asserts rx_short unchanged, not +1.
rx_empty/tx_full/raw_time/tx_free can naturally change and are not frozen.
`ready & READ` means locally buffered RX; `rx_used` describes the ring, not FIFO
length. The queued packet need not have nonzero ring rx_used. Only preflight/final
empty gates require ring rx_used=0. No fd close is equated with shutdown.

## Deadline and limitations

Finite total timeout 1..600000 milliseconds on local CLOCK_MONOTONIC, explicit
checks around every stage/attempt and <=10-ms poll waits, nonblocking device
fds, no ENOTCONN/recovery retries. EINTR and terminal poll bits fail closed.
This is NOT a hard real-time guarantee against a stuck kernel/driver lock,
close/ioctl or blocked stdout. Parent should supervise independently from the
actual host. Guest Linux monotonic time remains provisional under the known DT
timebase issue; no clock correction or physical-time claim is made.

## Executed local/offline validation

* Both static builds succeeded with warnings treated as errors; ELF inspection
  confirms architectures, static linkage/no interpreter/no dynamic section.
* 56 native test cases PASS: ASan/UBSan control-flow model for host and guest
  roles, including successful pass and TX EAGAIN, all fail-closed gates and
  deadline/identity/node/extra-packet/content errors, plus production argument
  rejection. Model's EFAULT is an actual Linux pipe read into the helper's
  actual PROT_NONE anonymous mapping; full pipe read confirms retention there.
  This demonstrates safe native syscall probing, NOT actual packet-driver
  EFAULT or RISC-V runtime behavior. Other model operations deliberately fake
  driver API behavior, clearly kept under offline-tests and never packaged.
* Existing actual host frontend + real core mock suite: 1311 checks PASS.
* Existing actual guest frontend + real core mock suite: PASS.
  These use mocked kernel/MMIO only; no physical device is touched.
* No RISC-V binary execution (no available qemu-riscv64); cross-compilation/ELF
  validation only. No claim the new helper has verified either actual API.

Only copy production source/header audit snapshots and the independently
reviewed correct-architecture production binary; do NOT copy the mock/harness
as a production utility. Parent's freshly verified mailbox/deployment and run
are separate operations, outside this task.
