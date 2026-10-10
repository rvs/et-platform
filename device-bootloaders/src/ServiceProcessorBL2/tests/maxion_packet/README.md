# Maxion packet firmware offline tests

**No hardware, UART, SSH, PCIe, flash or PMIC operation is performed.**
These are software models, not capacity/parity/ordering or recovery qualification.

## Run

From the monorepo root, with GCC (or `CC=clang`), Python 3 and Bash:

```sh
bash device-bootloaders/src/ServiceProcessorBL2/tests/maxion_packet/run.sh /tmp/mxp-firmware-tests
```

ASan+UBSan are enabled by default (`SANITIZE=0` disables them). Omitting the
output argument creates a temporary directory. **All executables, generated C,
logs and the device-API namespace link go outside the repository.** No installed
`/opt/et` headers or cross toolchain are needed for these tests.

* `mmio-model.c` directly includes the actual initializer/iATU source and shared
  ABI/core: full-page parity stores before any read, cold disabled independence
  and exact restore, preserved0..3, failed enable/disable/bounds, CRC352→416 DIR,
  no clear/rearm, unclaimed staging, late partial claim rejection and zero
  candidate/PC-MX/TRNG access while runtime SKIPPED.
* `generate-lifecycle.py` extracts the current production STOP/START/Wake/Boot,
  GetStatus and DM handler bodies into an offline peripheral fixture. Tests
  initialization/reset/eviction failure propagation and latch, unarmed ordinary
  boot/release/start/wake, and safe failed-init status.
* `arm-model.c` directly includes actual arm+MMIO source: stale/pretyped/invalid
  input, bounded timeout, exact current two-phase handshake, one-boot closure
  and simulated stuck candidate load→reset→default-SKIP zero-risky-access path.
  Valid arm works with Vault disabled/failed, with no Vault/DMA calls; metadata
  and DIR ID words exactly match the token. Missing/zero ID fails before probing.
  Golden vectors pin leading-zero bytes, unsigned high bits and four-word order.
* `generate-stop.py` combines the actual STOP body with actual firmware helpers:
  unclaimed OFFER preserved byte-for-byte, claim revoked before reset, late
  partial claim revoked after reset, reset/cache error latch, no queue clears.
* `sizeof-dir.c` measures the unmodified real DIR structures:72+24+8×32=352;
  canonical64-byte capability gives416, inside512.

Mocks only replace peripherals/I/O barriers, RTOS delay, cache/Vault operations
and unrelated image/build-version declarations. Message structs/IDs, HAL
register constants, DIR layouts, shared transport ABI/core and DIR CRC are real
source. Firmware cross-build remains a separate requirement.

## Firmware build

Use the existing `doc/Maxion/MaxionBringup.md` et-builder:24.04 / DEVARGS recipe,
with a **new external output directory**, no installation or known-good overwrite:

```sh
cmake <documented DEVARGS> -DBUILD_DOC=OFF -DENABLE_WARNINGS_AS_ERRORS=OFF \
    -DMAXION_PACKET_ENABLE=OFF <monorepo>/device-bootloaders
make -j8 maxion_boot_rom ServiceProcessorBL2_linux.bin
# Repeat in a separate new output tree with -DMAXION_PACKET_ENABLE=ON.
```

The option defaults OFF and is effective only for linux BL2. ON is **not**
hardware/deployment approval. The normal Vault/crypto behavior is untouched.
Armed initialization runs at the original early Maxion boot point, using the
verified operator-CSPRNG nonce as FW_ID, then initializes the whole page before
release. This feature has **no Vault/TRNG/DMA dependency or calls**, and no weak
fallback. The arm timer challenge is never used as an initialization identity.

## One-boot arm / recovery (parent operator only)

Compiled ON **defaults SKIP on every boot**. Before requesting anything, the
parent must review allocation/capacity, source masks/patterns, traffic exclusion,
SP_UART0 wiring/ownership, an independent reset/recovery route, and the patched
host driver. The old driver's unknown-region debug bug precludes armed support.

Generate a **new host-CSPRNG nonce for every arm/boot**, e.g. run this anew:

```sh
python3 -c 'import secrets; n=secrets.token_hex(16); print("MXPACKET REQUEST "+n)'
```

If the generated nonce is all zero, generate another. Never reuse cached output,
an old transcript or a manually chosen constant. Firmware relies on this trusted
operator/host freshness rule; it cannot detect cross-reset reuse without retained
state. This is an initialization identity, not a secret or authentication token.

1. Observe the live SP_UART0 DEFAULT-SKIP prompt. Within **5000 RTOS ticks
   (nominal5s; uncalibrated)** send
   `MXPACKET REQUEST <fresh nonzero32 lowercase-hex operator nonce>` plus CR/LF.
2. Wait for the CURRENT challenge after bounded stale-RX draining. Explicitly
   echo the exact printed `MXPACKET ARM <nonce>:<16hex current timer challenge>`
   line with CR/LF within the same bounded tick window.
3. This arms only the current BSS lifetime. Exit the one-shot operator session;
   **never leave an automatic responder running**. No flash flag or auto-rearm.
4. After a failed/hung experiment, parent uses only the approved independent
   reset/recovery procedure, **without sending another request/confirmation**.
   After bounded timeout, unarmed ON executes ordinary legacy boot/management
   without candidate4/PC-MX/TRNG access, permitting parent rollback.

The timer is only an operator interlock. After the SECOND exact challenge reply
verifies, the nonce's32 hex digits become16 bytes in textual pair order, packed
into four little-endian numeric wire words. Example
`0123456789abcdeffedcba9876543210` gives wire bytes
`01 23 45 67 89 ab cd ef fe dc ba 98 76 54 32 10` and words
`67452301 efcdab89 98badcfe 10325476`. No ID is stashed/exposed before confirmation.
Those exact words are FW_ID and appear only in verified ready safe DIR.
Unsupported/claimed/uncertain states fail stop; no full-page clear,
index reset, automatic rearm, or transparent crash recovery. Sampling alone
does not prove arbitrary late incoming NoC stores have drained. Source/model
tests do not authorize hardware or prove physical reset recoverability.
