# aifoundry1 card 0: authorized preparation, activation blocked

**October 11, 2026, final host check at 18:31:53 PDT
(`2026-10-11T18:31:53-07:00`).**
Following the [two-card survey](MailboxPacketAifoundry1Readiness.md), the user
explicitly authorized proceeding with **card 0**, with full rights.
That authorization was accepted. The remaining stop is **technical access and
recovery**, not a request to repeat the authorization.

**Subsequent user direction: eliminate both UART dependencies.** The
[headless implementation plan](MailboxPacketHeadlessPlan.md) replaces the
serial-based workflow below with host-controlled activation, autonomous SSH
and independent management-side shutdown receipts. The current staged image
does not yet implement it. Do not treat this historical UART prerequisite as
the requirement for the new design.

**Prepared and staged, not deployed.** No card reset, firmware write,
module installation/load/unload, DKMS change, service stop, clock/TDP change,
network configuration or guest boot occurred. Card 1 and the working soc5
session were not reconfigured; no soc5 hardware/console operation was performed.

## What was completed

### Host driver: modern-kernel compatibility and card-specific packet selection

Source commit **`32fb32f`**:

- Select the appropriate unaligned-access header for older/newer kernels.
- Replace obsolete `no_llseek` with NULL while retaining `nonseekable_open`
  and its seek/positional-I/O restrictions.
- Add optional read-only **`mx_packet_bdf`**, comparing the exact canonical PCI
  name before packet DIR reads, RNG, mapping or endpoint publication. This
  permits a future reviewed card-0 configuration using `0000:01:00.0`.

The selector is packet-only: ordinary PCI/management/operations still bind both
cards, and unloading/replacing the active module still affects both.
**Empty/default means all eligible cards**, not card-0-only selection.
Verify a nonempty exact selector and the live BDF mapping before enabling.
Other capability, ownership and mapping gates remain unchanged. No shared
wire/core/netdev semantics or guest driver sources changed.

Validation:

- Actual-frontend ASan/UBSan tests: **3,095 checks per mock kernel version**
  5.15, 6.8, 6.11, 6.12 and 7.0, independently rerun by the parent.
- Poisoned wrong-header paths, seek-contract checks and negative selector
  mutations; excluded/malformed BDFs have zero packet-start effects.
- Real external module builds for **6.8.0-138** and the target's exact
  **7.0.0-34-generic**, including the BDF selector: PASS.
- Discovery, shared core/netdev, guest frontend, userspace tooling and overlay
  offline regressions passed. Firmware models passed 1,153 mapping, 312
  lifecycle, 146 ARM/SKIP and 82 STOP-integration assertions.
- Independent offline review found no blocking driver/preparation defect.

The version matrix is mocked frontend compilation, **not real hardware testing
or a new real 5.15 build**. The selector fixtures exercise different devices
sequentially, not two live devices concurrently. Existing legacy stack-frame
warnings and unavailable `pahole`/`vmlinux` BTF warnings remain recorded.

### Target-specific firmware candidate

The existing **card-0 staged thermal image** was copied and its identity checked.
Only its two SP_BL2 reservations were replaced with the exact retained,
soc5-qualified EEFH image. No newly built or similarly named unqualified BL2
artifact was substituted.

| Artifact | SHA-256 |
|---|---|
| Card-0 staged base | `cbcd3aba16f5780609c76842669856ff851d1890e385d3e6fd4ab5614d1b4c47` |
| Qualified BL2, source `e9495ec` | `42acc4b0e9abf39ca9c520d87175996ceb91e278baaf8e0d7bd1d9eecec4b936` |
| Card-0 candidate container | `d339e18c6d3d008991e7df1ac82c4ca30da655489cbe559ef04071c563972db1` |
| Prepared exact-7.0 driver, **not loaded** | `490b07808e2181704db2974f247a8f6983ecff267f8dd99bfa0b0ac2a1d388db` |
| Installed driver, **unchanged** | `d876abdf63c2ef0f9c0b3f38b6b0fc25c097d63a5fcfaf1c1953ea5eb618ad51` |

Image checks passed type/entry/load bounds, body hash and slot fit. Independent
binary inspection verified partition/region headers and CRCs, replacement FILE
headers and payloads, and **every byte outside both SP_BL2 reservations unchanged
relative to the staged base**. The inherited PMIC1.6.1/46e4 fail-safe regions,
BL1, Minions, DDR/configuration and counters were preserved.

This is **not active-flash attestation or a raw-SPI recovery image**. It is a
candidate container for reviewed **inactive-partition OTA only**. Both source
container partitions holding a replacement does not authorize overwriting both
physical partitions. Active/inactive selection, actual target preservation and
rollback semantics still need review/checks immediately before a future write.
Image certificate checks also do not attest the target's current boot policy.
No private bootstrap or SSH material was added by this preparation.

## Staged artifacts

Root-only directory on aifoundry1:

`/root/maxion-card0-prepared.9Bl3hK/`

It contains the candidate firmware, exact-kernel module, reviewed source
snapshot/build log, retained Linux Image/native initramfs/OpenSBI `fw_jump`,
and the previously qualified static Dropbear/dropbearkey/SCP executables.
All eight staged binary/image hashes were verified on the destination.
`PREPARED-NOT-DEPLOYED.txt` explicitly records the activation block.

No installation or automatic activation script, boot DTB, entropy seed, SSH
private key or new service was staged. Fresh boot inputs and keys must be
generated for the actual target session, with trusted host-key pinning.
Existing soc5-hardcoded boot/OTA wrappers must not be executed against their
defaults; explicit target/console/holder adaptation remains part of deployment.

## Why activation stopped

A fresh metadata check still found no USB SP/Maxion UART, card programmer,
serial-redirection service/configuration or IPMI device on aifoundry1.
Generic `serial8250` tty entries are **not a verified card-console connection**.
Connections through another machine or an onsite recovery operator remain
unknown. Ordinary SSH is not independent recovery from a PCIe/NoC/host hang.

The retained firmware has an intentional **one-boot SP-UART ARM interlock**.
It defaults to SKIP, requires a fresh live challenge/response and performs
arming before launching the host management-command handler. Root rights or
an ordinary PCIe management request cannot substitute for that console path.
Its Maxion UART is also the current
boot-validation, trusted-key and retained-control guest-fencing path.
The interlock was not removed, auto-armed or replaced with a persisted token.

**Required next input:** the console host and device/port mapping for **card 0's
SP UART0 and Maxion UART1**, plus the independently available reset/recovery
route. Once verified, resume with fresh ownership/CI checks and the reviewed
legacy/default-off → firmware/default-SKIP → fresh armed single-CPU bring-up
sequence. The card-0 selector does not remove the need to coordinate both card
users for shared-module maintenance. Existing SDK use must stop on card 0 for
the entire eventual Linux session.

No maintenance reservation was left running and no services were stopped merely
to wait for physical access. No unsupported headless-bootstrap redesign or
unknown-MMIO probe was attempted.

## Final state and evidence

At **18:31:53 PDT**, both cards remained ET-bound at Gen4 x8; card0/1 still
mapped to `0000:01:00.0` / `0000:02:00.0`. The installed module remained
source version `47D26A305A0428B29FB7FC4` with the unchanged hash above.
Neither packet node existed. The CI runner, `et-usaged` and `et-opens` remained
active/running. `et-who --check` returned0, a snapshot only.

Two SSH session-establishment attempts timed out before remote command execution;
subsequent read-only checks and the completed build/destination hash verification
succeeded. These were retained transport failures, not card reset/boot attempts.
The independent review's then-pending exact-target build item is superseded by
the successful 18:25:54 target build receipt; its console/recovery and deployment
qualification cautions remain.

Evidence:
`/var/lib/shelley/work/mx-packet/aifoundry1-card0-prep-20261011.xU4Bj4/`
(pointer `current-aifoundry1-card0-prep`) and
`/var/lib/shelley/work/mx-packet/aif1-compat-prep/`.
Important files include `driver-build-result.log`, `parent-frontend.log`,
`firmware/preservation-check.log`, `independent-prep-review.md`,
`stage/SHA256SUMS`, and `stage-and-final-state.log`.
