# Native control/feature probes — explicit opt-in

Production `mxp-native-check.c`, `mxp-net-features.c`, and
`net-read-common.h` are byte-identical to the reviewed October 10, 2026
out-of-tree delivery in `mx-packet/native-hw-20261010.Eoapdd/tools`.
`SOURCE_SHA256SUMS` pins these exact bytes. Model/hook C bytes are also retained;
only runner/build paths and host-versus-sanitizer test selection are adapted.
No unused namespace mover, orchestration helper, bootstrap/seed, binary or
hardware transcript is imported.

From `device-bootloaders/src/Maxion/packet`, with a **new** output directory:

```
make OUT=/absolute/new/output native-hardware-tools
make OUT=/absolute/new/output native-qualification-test
make OUT=/absolute/new/output native-qualification-test-sanitize
```

Host static binaries: `OUT/qualification/native/host/{mxp-native-check,mxp-net-features}`.
Guest static RV64GC/LP64D binaries:
`OUT/qualification/native/rv64/{mxp-native-check,mxp-net-features}`.
`PRODUCTION.sha256` is generated under that native output directory.
Relocation/strict compiler flags/debug paths can change binary hashes despite
identical production source; qualify the freshly built artifact/provenance
before parent deployment. `HOST_CC`, `RISCV_CC`, `CPPFLAGS`, `CFLAGS` and `OUT`
use the packet Makefile's existing override conventions.

All targets are explicit. Neither `all`, `hardware-tools`, `initramfs-inputs`,
nor legacy qualification tests depend on them. `native-hardware-tools` only
compiles/hashes, never opens endpoints or runs probes. There is no automatic
packaging, deployment, namespace entry, network setup or live execution.
Never package `test-only/`; TEST_ONLY is defined only for separate model
translation units. Production has no runtime model/fd/selftest bypass.

## Manual use — sole hardware operator only

```
# Explicit healthy native control fd; parent supplies verified absolute path:
mxp-native-check --device /absolute/host/control/device --role host
mxp-native-check --device /dev/et_mx_packet --role guest

# Each endpoint must already be in its independently verified isolated netns,
# with the intended native interface named mxp0:
mxp-net-features --interface mxp0
```

The guest path is the existing driver's documented name, not discovery or
permission to open it. Parent must verify the actual binding/path, native mode,
exclusive ownership, healthy UP/UP and an idle network/no queued traffic first.
The raw one-packet API checker in the parent directory is **not** a replacement
for this control-only native checker.

Native checker: shared GET_INFO v1/192, requested role, UP/UP, no faults,
ready=0, exact flags/reserved/identity checks; second-open EBUSY; 16 denied
raw read/write calls using valid and real PROT_NONE pointers at 0/1/1500/1501
bytes; three zero-timeout polls with no readiness/errors; close/reopen retaining
IDs, sequences and counters, except permitted rx_empty growth. Exactly three
snapshots. PASS is exit0, ok:true, gate_mask=63, read=write=8, open=3, close=2,
get_info=poll=3 and raw_nonnegative_results=0. It performs no QUIESCE/reset,
network setup, retry or successful packet transfer. Unexpected raw acceptance
could leave input queued: stop/review, never auto-rerun or reset.

Only GET_INFO explicitly requests host diagnostic refresh; guest GET_INFO is
cached plus CSR_TIME. Native pumps operate independently, so no receipt
promises absence of background core/MMIO accesses. Five-second checkpoints
cannot interrupt a hung syscall. O_NOFOLLOW/lstat/fstat reject final symlinks
and detected node replacement; parent must own directory/path ancestry.
EBUSY, PROT_NONE and unchanged valid buffers establish observed copy/error
precedence, not instrumentation proof of every kernel user-copy/MMIO attempt.

Features helper is **read-only** on host and guest: positive ifindex,
ARPHRD_NONE, MTU68..1500; generic GFEATURES masks, optional GSSET_INFO/GSTRINGS
names, bounded sizes, explicit unavailable-name errors, active/available/
requested/never_changed and immutable flags. It never changes features,
link/addresses/routes, enters a namespace or falls back to root/another
interface. `immutable = !available || never_changed` describes changeability,
not hardware-offload proof. Native DEFAULT software-feature policy is retained;
historical raw/TUN results keep their original settings and are **not**
offload-matched native comparisons. Current flags cannot prove untouched
defaults or establish throughput.

## Offline and parent-owned evidence boundaries

Tests run host static or ASan/UBSan syscall models for both control roles and
the feature query; exact per-call JSON receipts live under
`OUT/qualification/native/test-output/{host,sanitize}/`.
The operational device/network syscalls are never forwarded. Actual production
smoke tests use only rejected arguments, regular/missing files and a final
symlink; no physical character device or interface is queried. Both production
architectures and both static model architectures receive ELF/static checks.
Hook exclusion applies only to production; models intentionally contain hooks.
RV64 is compiled/inspected, not executed by these tests.
Models are not kernel/driver/concurrency/silicon qualification.

During integration the sole hardware operator (parent) reported healthy native
control gate63 on **both** endpoints and successful read-only feature receipts
on **both** endpoints. This is attributed operator evidence, not fresh
observations by the integration agent or qualification of these relinked
repository artifacts. The parent-owned
[hardware report](../../../../../doc/Maxion/MailboxPacketNativeNetdevQualification.md)
records the exact deployed artifacts, two fresh sessions, measurements and
handoff. Integration itself is offline only.
