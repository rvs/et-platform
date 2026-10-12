# aifoundry1 cards 0 and 1: Maxion Linux/native-IP/SSH readiness

**Survey completed October 11, 2026 at 17:38:33 PDT
(`2026-10-11T17:38:33-07:00`).** Follow-up to the
[aifoundry3 checks](MailboxPacketAifoundry3Readiness.md), using host metadata,
bounded firmware getters, an isolated exact-kernel build and offline source
review. This is **not a hardware deployment or qualification**.

**Later, user-authorized card-0 preparation:** see the
[18:31:53 handoff](MailboxPacketAifoundry1Card0Preparation.md).
It adds kernel compatibility and an exact-BDF packet selector, and stages
artifacts, but activation remains blocked on verified console/recovery access.
The survey's source observations below describe its earlier commit/state.

**Card 0 is the closer match to the existing recipe. Card 1 requires a new
Linux memory layout.** Both remain gated by administrator-approved ownership,
reviewed target firmware, SP/Maxion consoles and independent recovery.
Neither received a Linux boot, packet-capability/MMIO probe, ping or guest SSH.
No reset/retrain, flash, module installation/load/unload, clock/TDP change,
service interruption or network configuration change was performed.
The working esperanto-soc5 session and aifoundry3 were not touched.

## Fresh per-card observations

The card numbers below were matched to the ET driver's read-only `devnum`
attribute. Reconfirm this mapping before future operations; enumeration numbers
are not persistent hardware identities.

| Item | Card 0 | Card 1 |
|---|---|---|
| PCI BDF | `0000:01:00.0` | `0000:02:00.0` |
| Vendor/device | `1e0a:eb01` | `1e0a:eb01` |
| Link reported by sysfs | 16.0 GT/s, x8 | 16.0 GT/s, x8 |
| Firmware-reported DRAM | 32 GB | 16 GB |
| BAR0 aperture | 32 GiB | 32 GiB |
| Host BAR0 range | `0x6800000000–0x6fffffffff` | `0x6000000000–0x67ffffffff` |
| Firmware release | 1.4.0 | 1.4.0 |
| BL1 / BL2 | 0.22.0 / 0.22.0 | 0.22.0 / 0.22.0 |
| Master Minion | 0.25.1 | 0.25.1 |
| PMIC | **1.6.1** | **1.3.0** |
| Native packet node | Absent | Absent |
| Current Linux RAM window | Within reported capacity; not reserved/tested | **Outside reported capacity** |

These are current getter results, not the older pre-October7 firmware versions
in some lab guides. Firmware revision strings do not attest active image bytes
or establish Maxion/packet support. Memory-size results are configuration
reports, not DRAM tests; the BAR aperture is not proof of physical backing.

### Queries respected the two-card management-tool trap

The installed stock `/opt/et/bin/dev_mngt_service` opens **both** management
nodes even with `-n 0` or `-n 1`, and ignores the fork runtime's `ET_DEVICES`
selection. Consequently each of the four invocations:

- Required `et-who --check` to report no owners on either card.
- Read-only-opened and nonblockingly locked **both** existing
  `etsoc-shire0.lock` and `etsoc-shire1.lock` files.
- Rechecked ownership/device holders after acquiring the locks.
- Used a nine-second outer timeout, seven-second CLI timeout and bounded
  management wait, releasing both locks after that invocation.

Only `DM_CMD_GET_MODULE_FIRMWARE_REVISIONS` and
`DM_CMD_GET_MODULE_MEMORY_SIZE_MB` were sent, once each per card; all succeeded.
No firmware-boot-status, trace extraction, reset, Maxion-control or packet
discovery command was sent. An idle ownership snapshot is not a reservation
or permission for a long-lived Linux session.

## Shared host and exact-kernel compile probe

Root SSH works. The host is Ubuntu 24.04.5 LTS, x86_64, running
`7.0.0-34-generic`, with exact headers and matching GCC13.3 available.
The installed et-soc1 0.20.0 module has source version
`47D26A305A0428B29FB7FC4` and no packet opt-in parameters.

A source archive from `d22587b`, containing the driver and shared mxpacket
headers, was built in a fresh root-owned directory with `nice -n 19`,
`make -j2` and `x86_64-linux-gnu-gcc-13`:

1. Original source: failed on missing `asm/unaligned.h`.
2. Header-only adaptation: failed on removed `no_llseek`.
3. Both build-copy adaptations: **PASS**, linked module with matching vermagic
   and `mx_packet`, `mx_packet_netdev`, `mx_packet_poll_us` parameters.

As on aifoundry3, the isolated copy used `linux/unaligned.h` and `.llseek = NULL`,
retaining `nonseekable_open()`. This unconditional header change is not a
production compatibility patch for the qualified Linux5.15 host. Repository
driver/core/helper sources and installed/DKMS source registration were unchanged.
No module was installed, signed, loaded or tested against either card.
Logs retain legacy stack-frame warnings, unavailable/different `pahole` and
skipped BTF generation due to unavailable `vmlinux`.

- Build-only module SHA-256:
  `0213507066b5dc09dbdbe948bc7ee8a2ba349e50c9f185e86a0ba6e553c21d0e`.
- Installed `.ko.zst` SHA-256, unchanged before/after:
  `d876abdf63c2ef0f9c0b3f38b6b0fc25c097d63a5fcfaf1c1953ea5eb618ad51`.
- Remote build-only directory: `/root/maxion-native-survey.OA9ByO/`.

The GitHub Actions ET-SoC-1 runner, `et-usaged` and `et-opens` remained
active/running. Demo/chatbot and board-clock-guard units were not installed.
The SSH session sees `/`, `/run` and `/root` writable and shares PID1's mount
namespace, unlike the surveyed aifoundry3 session. No mount or namespace was
changed. Writable paths do not override the shared-lab maintenance rules.

## Card 1: separate the Linux layout from the SRAM mailbox

The [current Linux recipe](../../src/Maxion/linux/README.md) places its 1-GiB
RAM window at `[0x8600000000, 0x8640000000)`, **24–25 GiB above DRAM base**
`0x8000000000`. Its Image is at `0x8600200000`, source DTB at `0x860f000000`,
and initramfs at `0x8610000000`. All these high placements exceed card 1's
16-GiB configured capacity, whose exclusive end is `0x8400000000`.
Do not stage the existing high-address recipe there or rely on address mirroring.

A reviewed card-1 port must relocate the RAM window, Image/jump target, source
DTB and initramfs consistently, including artifact bounds and initrd end.
The DTS supports `MEM_BASE`/`MEM_SIZE`, and the OpenSBI build supports
`FW_JUMP_ADDR`; configurability is not a qualified replacement layout.
OpenSBI at `0x8004200000` and its relocated DTB at `0x8006400000` still need
ownership, even though they are below the 16-GiB limit. No lower layout was
selected, staged or tested in this survey.

By contrast, the packet page at BAR0 offset `0x7fffff000` maps **mailbox SRAM
`0x30001000`**, not DRAM at the end of a 32-GiB allocation. Firmware iATU0 maps
the installed DRAM extent; iATU4 separately maps the SRAM page into aperture
space outside that extent. The 16-GiB capacity does **not inherently preclude
the mailbox**, given the observed 32-GiB aperture. Actual iATU ownership,
independence, capability publication and mapping are still unqualified here.

Primary sources:

- [Shared discovery constants](../../../et-common-libs/include/transports/mxpacket/discovery.h).
- [Mailbox mapper](../../src/ServiceProcessorBL2/driver/maxion_packet_iatu.c),
  `Maxion_Packet_Map`.
- [DRAM PCIe mapping](../../src/ServiceProcessorBL2/driver/pcie_configuration.c),
  `ddr_get_memory_size`/`config_inbound_iatu_0`.
- [Linux DTS](../../src/Maxion/linux/etsoc1-maxion-linux.dts) and
  [OpenSBI build](../../src/Maxion/opensbi/build-opensbi.sh).

Card 0's larger capacity does not reserve the Linux addresses. On either card,
exclusive ownership must cover Linux RAM, OpenSBI/firmware-update scratch and
the relocated DTB: no conflicting SDK allocation/workload or OTA.

## Multi-card deployment needs explicit isolation

In the [host driver](../../../et-driver/et_packet.c), packet enable, native mode
and polling interval are **module-global**, not per-BDF settings. Each bound
card is considered separately using its own capability/mapping/session, but
there is no packet BDF allowlist. Absent capability prevents candidate-page
access and retains ordinary management; it is not proof of per-card opt-in.

Replacing the module file on disk alone does not replace running code.
Unloading/reloading the active common PCI driver affects **both bound cards**;
do not force removal or treat it as a one-card maintenance operation.
Coordinate both users and the CI runner for that transition.

Native names `etmx%d` are allocated independently of `etN` control-node numbers.
A future dual-card deployment needs verified BDF/node/netdev association,
separate host namespaces, control holders, bootstrap identities, SSH credentials,
known-host pins and wrapper selectors. Do not replay the singleton `maxion-user`
recipe twice or assume `etmx0` necessarily belongs to inventory card 0.
Namespaces neither reserve card memory nor isolate module-global options.
Concurrent two-card operation and unaffected other-card SDK use remain untested.

## Firmware, consoles and recovery still block activation

Both staged October7 thermal-image manifests name source `89e1b4f` and
**production BL2**, with distinct fail-safe PMIC guards:
card 0 `1.6.1/46e4`, card 1 `1.3.0/d77f`. These are staged-file receipts,
not active-flash readbacks. No evidence established the required reviewed
Linux/packet BL2 plus fresh one-boot SP-UART ARM/bootstrap support.
Never clone soc5's complete flash or interchange the two card-specific images;
preserve each target's board, DRAM and PMIC data.

No USB card UART or FTDI/SEGGER/Atmel programmer was visible. The visible
32-MiB `mtd0` is the **host BIOS**, not either card's flash; no MTD data was read.
Console/recovery connections on another machine remain unknown.
The current procedure needs SP UART for fresh arming and Maxion UART for
boot confirmation, trusted SSH key pinning and retained-control guest fencing.
Any alternative is new reviewed work, not permission to bypass those gates.

Before activation: administrator-approved exclusive-use/maintenance arrangements
(normal device holds are limited to ten seconds), verified console/recovery,
reviewed target firmware/driver, and fresh single-CPU boot/memory/timer/native-IP/
SSH qualification. Card 1 additionally needs the relocated memory layout.
Keep each existing board policy; do not copy aifoundry3's clock pin.

## Evidence and final handoff

Local evidence:
`/var/lib/shelley/work/mx-packet/aifoundry1-survey-20261011.4FlD37/`
(pointer `current-aifoundry1-survey`), including host/lab inventory,
`bounded-query.sh`, all four getter receipts, three build attempts and patch
under `target-build/`, `offline-layout-review.md`, layout/receipt checks and
`final-state.log`.

At the final timestamp both cards remained ET-bound at Gen4 x8, the installed
module hash/source version were unchanged, all three shared services above were
still running, neither packet node existed and `et-who --check` returned0.
No continuing reservation or health/performance certification is implied.
