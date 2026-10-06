# Running code on the ET-SoC-1 Maxion cores (OpenSBI / Linux bring-up study)

Status: research + untested prototype (2026-10-05). Nothing in this document has
been run on silicon yet except where explicitly stated ("evidence from the
card"). Everything is derived from the `et-platform` sources, the ET-SoC-1
Programmer's Reference Manual (PRM), the Preliminary Datasheet and the ET-SoC
Errata (all in `aifoundry-org/et-man`), and one captured console log of this
card.

## TL;DR

* **Yes, this is feasible, and the hard part has already been demonstrated on this
  card**: a captured SP log (`work/logs/flash-20261005-180026/sp.log`, BL2 0.22.0
  "linux" variant built 2026-04-06) shows `MAXION has booted!`, i.e. Maxion
  hart 0 came out of reset, executed the 76-byte stub the SP had copied into the
  Maxion boot RAM (`R_MX_ROM`, 0x1_0000) and wrote `0xDEADBEEF` into the
  Maxion->SP mailbox (0x3000_0000). The stub in that BL2 is byte-identical to
  `src/Maxion/Bootrom/bootrom.S` at `836a4ab`. DRAM had been initialised and the
  Maxion PLLs programmed (933 MHz uncore / 1.5 GHz core) before that.
* **Nothing has ever been printed on the Maxion UART** because the stub does not
  print anything. The Maxion console is **PU UART1** (0x1200_7000, DesignWare
  8250-compatible, 32-bit registers, programmed to 115200 8N1 by SP BL2 for
  every variant). On the PCIe dev card V3 the PU UARTs are wired to the FT4232H
  ("UART 2"/"UART 3" in the board block diagram), i.e. it is almost certainly the
  **`ttyUSB3` that the current notes call "unused"**. (`usb3.log` of the run
  above is empty, as expected.)
* **What is missing is firmware, not hardware**: a boot stub that prints and hands
  over, a way to get an image into DRAM, and an OpenSBI platform description.
  All three are prototyped in this tree (see "What is in this tree now"):
  `bootrom.S` (banner on UART1, CPU ids + traps reported through the mailbox,
  jump to a next stage), `Maxion_Boot()` in BL2 (boot vector, parameter block,
  optional `MAXION_BL1` flash region load, status report incl. the CLINT
  frequency), an OpenSBI generic-platform DTS + build script + hello payload.
  Everything compiles (BL2 linux/production/testframework variants, OpenSBI
  `fw_payload.bin`, `MAXION_BL1` EEFH image).
* The realistic sequence is: (A) flash the new linux-variant BL2 *without* a
  Maxion image and read the banner on ttyUSB3 + the SP report (ISA, hart ids,
  mtime rate, DRAM probe); (B) add the `MAXION_BL1` region with OpenSBI
  `fw_payload` to the flash image and expect the OpenSBI banner + "Hello from
  S-mode"; (C) add a DM command so OpenSBI/Linux images can be staged from the
  host over PCIe instead of reflashing; (D) single-core Linux.
* Main risks: unknown CLINT `timebase-frequency` (measured by the new BL2 code),
  hart ids / ISA details (reported by the stub), errata (notably "do not use
  LR" -> single core + coherence probes disabled first), the PU PLIC being
  shared with the Master Minion (OpenSBI's cold init zeroes all source
  priorities -> only harmless while the MM has not started yet; needs a 3-line
  OpenSBI patch for anything beyond that), and DRAM placement (the ET software
  stack has repurposed the "Maxion subregion" the hardware designers reserved
  for Linux).

## 1. The Maxion subsystem (hardware facts)

Sources: PRM ch. 15 (memory map), Datasheet 2.2.7/2.5.2/6.4.2/6.6.2, Errata
ch. 2/3, `etsoc-hal/include/hwinc/{hal_device.h,sp_cru_reset.h,sp_cru.h,sp_misc.h}`,
`etsoc_hal/inc/pu_plic.html`.

* Four identical ET-Maxion cores: 64-bit, single-threaded, superscalar,
  out-of-order, with FPU, PMP, S-mode (PLIC has S contexts, errata talk about
  the S-mode PTW), 48-bit VA / 40-bit PA (errata 3.24), MISA.X wrongly 0
  (errata 3.8). They live in the I/O Shire ("Maxion Neighborhood") together
  with the SP, PCIe, and the 4 MB I/O-shire cache which is used as their
  private L2 (`Maxion_Shire_Cache_Partition()`: 4 x 1 MB L2, no L3/SCP).
  The uncore is a TileLink/rocket-chip style complex (debug module at 0x0 with
  the standard DMI register layout, CLINT at 0x200_0000, "bus error units",
  "feature control" registers, ...).
* Memory map as seen by the Maxion (and the SP, which can reach all of it):

  | region | address | notes |
  |---|---|---|
  | R_MX_DBG_CTLR | 0x0000_0000 (4K) | debug module, DMI registers memory mapped at +0x40 (dmcontrol) ... +0x100 (haltsum0), debug ROM at +0x800. SP-accessible: the SP can act as a debugger (halt, abstract commands) once `rm_max_warm.debug_rstn` is released |
  | R_MX_ERR_DEV | 0x3000 | error device (bus error on access) |
  | **R_MX_ROM** | **0x1_0000 (8 KB)** | **boot RAM**: plain SRAM, R/W for SP and Maxion, this is where the stub goes; default reset vector |
  | R_MX_FEATURE_CTL0..3 | 0x10_0000.. | per-core defeature registers (serialize-all mode etc.) |
  | R_MX_SRAM_RM | 0x10_4000 (16K) | SRAM |
  | R_MX_BUS_ERR0..3 | 0x20_0000.. | per-core bus error / MCE unit (interrupt enables default off) |
  | R_MX_GLOBAL_ATOMIC0..3 | 0x30_0000.. | atomic units |
  | R_MX_CLINT | 0x200_0000 (64K) | standard CLINT: msip0..3 @+0, mtimecmp0..3 @+0x4000, mtime @+0xBFF8 (also readable by the SP) |
  | R_PU_PLIC | 0x1000_0000 (32M) | shared PU PLIC, 41 sources (UART1 = 15). Targets: 0/1 SP cascade, **2+2n M-mode / 3+2n S-mode of Maxion n**, 10/11 Minion |
  | R_PU_UART1 | 0x1200_7000 | **Maxion console** (datasheet 6.4.2), DW_apb_uart, `reg-shift=2`, `reg-io-width=4`, sclk 25 MHz |
  | R_PU_STATIC | 0x1400_0000 (256K) | SRAM "for use only by the Maxion cores and the SP" |
  | R_PU_MBOX_MX_SP | 0x3000_0000 (4K) | Maxion->SP mailbox SRAM (proven writable from Maxion) |
  | R_PU_MBOX_PC_MX / MM_MX / SRAM_MM_MX | 0x3000_1000 / 0x2000_5000 / 0x2000_4000 | mailboxes to PCIe host / Master Minion |
  | R_PU_TRG_MAX | 0x3000_4000 | Maxion -> SP interrupt trigger (IPI_TRIGGER), cleared by SP at R_PU_TRG_MAX_SP 0x3000_6000 |
  | DRAM | 0x80_0000_0000 ("low", cached in L1/L2/L3) and 0xC0_0000_0000 ("high", cached in L1/L2 only, not L3 - Maxion only) | 32 GB on this card; see 2.6 for who owns what |
  | SCP region | 0x8000_0000..0xFFFF_FFFF | scratchpads incl. the I/O shire's own 4 MB (shire id 254) |

* Reset/clock/power, all driven by the SP (`R_SP_CRU` 0x5202_8000, `R_SP_MISC`
  0x5202_9000, `R_SP_PLLMX0/1` 0x5800_0000/0x5800_1000, PMIC rail "MXN"):
  * `rm_max_cold` (0x210) bit 0; `rm_max_warm` (0x214) bit 0 uncore, bits 7:4 the
    four core resets, bit 12 debug module; `rm_max` (0x328) bits 0/1 uncore/core PLL.
  * `cm_max` (0x100): bit 0 `pll_sel` (0 = reference clock, 1 = PLLs), bit 4 clk_off,
    stable/loss status bits. Out of reset the Maxion runs from the 100 MHz
    reference clock, so PLL programming is optional for bring-up.
  * PLLMX0 = core PLL (mode 3 = 1.5 GHz), PLLMX1 = uncore PLL (mode 28 = 933 MHz),
    programmed through the same HPDPLL code as the SP PLLs. Errata 3.26: the PLL
    registers are only accessible while the uncore runs <= 200 MHz (the code
    always switches to bypass first). Errata 7.1: APB hold-time violations on
    these two PLLs -> the existing retry/verify logic in `configure_pll()`.
  * `MAX_RESET_BOOT_VECTOR_LO/HI` (0x5202_9028/2C): 40-bit reset vector,
    documented reset value 0, **never written by any BL2 so far - and the cores
    nevertheless started at 0x1_0000** (see 3). The prototype writes it
    explicitly.
  * `MAXSHIRE_DEFEATURE_PROBES` (0x5202_9038) bit 0: disables coherence probing
    in the Maxion shire ("single core mode") - relevant for errata 3.33.
  * Nominal core voltage 850 mV (`MXN_DEFAULT_BOOT_VOLTAGE`, PMIC register 0xD).
    `set_system_boot_voltages()` later in BL2 does not touch the MXN rail.
* Timers: SP and PU RISC-V timers tick at 10 MHz (datasheet 6.6.2); the Maxion
  CLINT "is implemented differently" - its rate is **unknown** and must be
  measured (the new BL2 code reads mtime before/after a 1 s delay).

## 2. What the open-source firmware does today (code trace)

### 2.1 Build system
* `device-bootloaders/src/Maxion/Bootrom/CMakeLists.txt`: assembles `bootrom.S`
  with `-march=rv64gc -Ttext=10000`, `objcopy -j .text` -> `gs_maxion_bootrom.bin`
  -> `xxd -i` -> `maxion_bootrom.h` (`static unsigned char gs_maxion_bootrom_bin[]`).
* `ServiceProcessorBL2/CMakeLists.txt`: five BL2 variants. Only
  `LINUX_MODE=1` builds compile `driver/maxion_configuration.c`,
  `emmc_controller.c`, `mmc_gpt_reader.c`: the **`linux`** variant
  (`FAST_BOOT=0 TEST_FRAMEWORK=0 LINUX_MODE=1`, 473K code region) and the
  `testframework` variant (`LINUX_MODE=1` "because of maxion tests"). The
  `production` variant has no Maxion code at all (that is what the card runs
  today, see `work/et-dev/README.md`).

### 2.2 bootrom.S (before this change)
76 bytes, "cosim bootrom": hart 0 only; `a1 = _start+256` (where a DTB was
meant to be), `dcsr = 0x603`, `dpc = 0x80_0000_0000`, then write `0xDEADBEEF` to
0x3000_0000 and spin in `wfi`. The `dret` after the spin is dead code. The
debug-CSR writes are leftovers from an RTL co-simulation setup where the core
started in debug mode; on silicon they did not trap (see 3), so the stub worked
as a "proof of life", nothing more. Intent visible in the addresses: M-mode
code at 0x80_0000_0000 ("DRAM/Mcode" in the sysemu memory map), an OS at
0x80_0080_0000 ("DRAM/OS").

### 2.3 BL2 linux variant, `common/main.c::taskMain()` (order matters)
1. PMIC, PCIe (link already up from ROM), active shire mask from fuses,
   `Initialize_Minions()`, NOC remap, host/MM interfaces, DIRs, NOC PLL.
2. `flashfs_drv_init()`, `configure_memshire()` -> **DRAM is initialised here**.
3. `#if LINUX_MODE && !TEST_FRAMEWORK`: eMMC probe (prints "not present" on this card),
   then `Maxion_Init(MAXION_PLL_MHZ_933, MAXION_PLL_MHZ_1500)`:
   * `Maxion_SetVoltage()` (850 mV or VMIN LUT; the card's LUT is invalid -> default)
   * `Maxion_Reset_Cold_Release()`, `Maxion_Reset_Warm_Uncore_Release()` (writes
     0x1 - also clears the core and debug bits)
   * `Maxion_Shire_Channel_Enable()` (IOShire `SHIRE_CONFIG`: NEIGH_EN=0xF,
     CACHE_EN, SHIRE_ID=254), `Maxion_Shire_Cache_Partition()`
   * `Maxion_Reset_PLL_Uncore_Release()`, `..._Core_Release()`,
     `configure_maxion_pll_uncore(28)`, `configure_maxion_pll_core(3)` (both via
     `cm_max.pll_sel` bypass). **The return value of `Maxion_Init()` is ignored** by
     main.c, so a PLL failure does not stop the boot (it only logs).
   * then (old code) `Maxion_Initialize_Boot_Code()` (memcpy of the stub to
     0x1_0000), `Maxion_Reset_Warm_Core_Release()` (`rm_max_warm |= 0xF0`),
     `vTaskDelay(1000)`, `Maxion_Check_If_Booted()` (mailbox == 0xDEADBEEF?).
4. Minion shire PLLs, minion firmware load to DRAM (`load_firmware()` for
   MACHINE/MASTER/WORKER_MINION), MM launch, PCIe ATUs/BAR0, watchdog, thermal
   management, "SP Device Ready".

So the Maxion is started **after DRAM init and before the minion firmware is
loaded**; the minion firmware lives at 0x80_0000_0000..0x80_0400_0000 and is
untouched by the Maxion as long as the Maxion code is placed elsewhere.

### 2.4 Plumbing that already exists for a Maxion image
* Flash file system: region id `ESPERANTO_FLASH_REGION_ID_MAXION_BL1` is fully
  handled (`flashfs.c`: scan, `maxion_bl1_region_index`, file info, reads),
  `firmware-flash-tool` understands `"MAXION_BL1"` in templates.
* Signed image format: `ESPERANTO_IMAGE_TYPE_MAXION_BL1 = 7`, certificate
  designation `MAXION_BL1_CA`, OTP revocation counter index 237, and
  `services/firmware_loader.c::load_firmware(ESPERANTO_IMAGE_TYPE_MAXION_BL1)`
  (reads the header, verifies, copies the load regions into DRAM through the
  uncached 0xC0 alias, zero-fills bss). It was unreachable: nobody called it and
  `get_kdk_derivation_data()` returned -1 for that type (fixed here).
  `work/et-dev/bin/et-mkimage maxion <elf> <img>` already produces type-7 images.
* Test framework (`tf_maxion_tests.c`, TF commands 56..59 over PU UART1):
  init/PLL steps only, no code loading. Generic `TF_CMD_SPIO_IO_WRITE` has a
  32-bit address and therefore cannot reach DRAM.
* `sw-sysemu` does not model the Maxion at all (`MaxionRegion`: reads return
  the reset value, writes are dropped, only the SP may touch it) - the simulator
  cannot be used for any of this.
* Management API: `MODULE_MAXION` voltage get/set, nothing else.

## 3. Evidence from the card (2026-10-05 18:00 run, `work/logs/flash-20261005-180026/`)

`flash-hybrid.bin` carried BL2 "0.22.0, 0acfbd14b-dirty_2026-04-06 (linux)".
Disassembling the SP_BL2 region of that image (extract with
`esperanto_flash_tool extract <img> 15 bl2.img`, strip the 3228-byte EEFH header,
`objdump -D -b binary -m riscv:rv64 --adjust-vma=0x40400000`) shows exactly the
`Maxion_Init` + stub + release + check sequence of 2.3 and the stub bytes are
identical to the master `bootrom.S` build. Observed:

```
configure_memshire: ddr_config completed
MAIN:[txt]Maxion 0 .. 4
MAXION has booted!
MAIN:[txt]Maxion 5
MAIN:[txt]Minion Shire PLL Enable
load_firmware: Loaded MACHINE_MINION firmware. ...
```

Conclusions that de-risk the plan:
1. The cores leave reset and fetch from 0x1_0000 with `MAX_RESET_BOOT_VECTOR`
   untouched (no store to 0x5202_9028/2C anywhere in that BL2).
2. M-mode writes to `dcsr`/`dpc` do not trap on this core (or at least did not
   prevent reaching the mailbox store).
3. Maxion stores to the PU mailbox region work (NoC path Maxion -> PU).
4. No "Error programming Maxion ... PLL" was logged (ERROR level is visible at
   the default WARNING log level) -> the PLLs locked at 933/1500 MHz.
5. The rest of the SP boot (minion firmware, PCIe, MM heartbeat) was unaffected
   by a running (parked) Maxion.
6. Signatures are ignored on this card ("BL2 CRT/SIG/HASH IGN"), so an
   unsigned `MAXION_BL1` image is fine, exactly like the minion images.

## 4. Gaps and bugs found in the existing code

| where | issue | status |
|---|---|---|
| `bootrom.S` | debug-mode leftovers (`dcsr`/`dpc`), `dret` unreachable, no output, no trap vector (errata 3.23: mtvec resets to 0 == MMIO hole; any trap = undefined behaviour, errata 3.4) | rewritten |
| `main.c` | boot vector never programmed; `Maxion_Init()` status ignored; no diagnostics beyond one word | `Maxion_Boot()`; status still non-fatal on purpose |
| `reset.c` | `Maxion_Reset_Cold_Assert()` cleared bit 4 of `rm_max_cold` instead of bit 0; `Maxion_Reset_Warm_Uncore_Assert()` cleared the core bit instead of the uncore bit (both unused so far) | fixed, `Maxion_Reset_Debug_{Release,Assert}` added |
| `firmware_loader.c` | `load_firmware(MAXION_BL1)` always failed in `get_kdk_derivation_data()` | fixed (placeholder derivation data like the minion ones) |
| `Maxion_Reset_Warm_Uncore_Release()` | writes the whole register (drops core/debug bits) - harmless at init, wrong as a general helper | left as is, documented |
| flash layout | no `MAXION_BL1` region in any template; ~750 KB free per 2 MB partition in the current layout (usage ~1.3 MB) | template snippet below |
| sysemu | no Maxion model | not addressed |

## 5. Errata that matter for OpenSBI / Linux on the Maxion

* 3.23 `sfence.vma` fetches from `mtvec`, which resets to 0 -> set `mtvec` first
  thing (stub does; OpenSBI does in `_start_warm`).
* 3.5 speculative bus errors on data accesses -> keep the MCE/bus-error
  interrupts disabled (default) and/or restrict with PMP; NoC "pass everything"
  reprogramming is the documented workaround. OpenSBI's PMP setup is fine
  (4 KB multiples, errata 3.34).
* **3.33 stores to an E-state D-cache line may be dropped when a probe hits the
  same set; "don't use LR"**. Linux cannot avoid LR/SC (cmpxchg, qspinlock
  fallbacks). Mitigation for bring-up: one core + `MAXSHIRE_DEFEATURE_PROBES=1`
  (no probes -> no bug). SMP Linux on four Maxions is a later, riskier step.
* 3.18 custom prefetch cacheop hangs the core; 3.22 custom flush ops are
  non-standard -> nothing standard uses them.
* 3.36 cache-error interrupt reports mcause as a timer interrupt -> keep those
  interrupts disabled.
* 3.6 debug single step needs "serialize all" defeature mode (only for a
  debugger via the DMI).
* 3.26/7.1 PLL register access constraints (already handled by the SP code).
* 3.24/3.32 mtval/stval sign extension at bit 48 - cosmetic.
* 3.1/3.4 undefined addresses in the Maxion space hang or misbehave - don't.

## 6. The plan

### Phase A - banner on PU UART1 (no new image, this tree)
Build the `linux` BL2 from this tree, wrap with `et-mkimage bl2`, flash (OTA or
J-Link, as in `work/et-dev/README.md`), capture **ttyUSB1 (SP) and ttyUSB3**.
Expected on ttyUSB3:

```
[MAXION] boot stub, hart 0000000000000000 misa=800000000014112d mvendorid=... marchid=... mimpid=... mtime=...
```
(`misa` would read `800000000014112d` for rv64imafdc with S and U modes.)
```
```

and on the SP console (level CRITICAL, always shown):

```
MAXION has booted!
MAXION: hart stage [0..3] = 2 1 1 1 (1=alive 2=banner 3=jumped)
MAXION: mhartid [0..3] = 0x0 0x1 0x2 0x3
MAXION: misa=0x... mvendorid=0x... marchid=0x... mimpid=0x... mtime@boot=0x...
MAXION: probe value=0x0
MAXION: mtime advanced by N ticks in 1000 ms (~F Hz)
```

What each outcome means:
* banner on ttyUSB3 -> UART path OK, console solved; `misa` tells I/M/A/F/D/C/S/U;
  `F` is the DT `timebase-frequency`.
* SP shows stage 2 but ttyUSB3 silent -> either the FT4232H channel mapping is
  different (try ttyUSB2/0 captures too) or UART1 is not reachable from the
  Maxion; then the `TRAP` line (mcause 5/7 = load/store access fault, mtval =
  address) tells which.
* stage 0 everywhere -> cores did not run; check `MAX_RESET_BOOT_VECTOR` write,
  try without PLLs (`cm_max.pll_sel = 0`), release `debug_rstn` and inspect
  via DMI (section 8).
* `TRAP ... mcause=2` (illegal instruction) with mepc inside the stub -> an
  unsupported instruction (`csrci`/`fence.i`/`wfi`?), fix the stub accordingly.

Everything in the stub is reported twice (UART + mailbox) precisely so that the
first run is informative no matter what fails.

### Phase B - OpenSBI from flash (`MAXION_BL1` region)
1. `src/Maxion/opensbi/build-opensbi.sh` builds OpenSBI generic
   `fw_payload.bin/.elf` (FW_TEXT_START 0x80_0420_0000, hello payload at
   +0x80000, embedded DTB copied to +0x100000) with Ubuntu's
   `gcc-riscv64-linux-gnu` (the `/opt/et` bare-metal linker cannot create PIEs,
   which OpenSBI requires). Fix `timebase-frequency` and `riscv,isa` in
   `etsoc1-maxion.dts` with the phase-A numbers first.
2. `work/et-dev/bin/et-mkimage maxion out/fw_payload.elf out/maxion_bl1.img`
   (321 KB, 3 load regions, entry 0x80_0420_0000).
3. Add to the flash template (`esperanto_flash_tool create`, see
   `work/et-dev/base-v2-template.json` / `et-boards/firmware/templates`):
   ```json
   { "id" : "MAXION_BL1", "file" : "out/maxion_bl1.img" }
   ```
   in both partitions (or only the one being booted). Reserved size is the file
   size rounded to 4 KB blocks; the partition has ~750 KB free.
4. Boot. `Maxion_Boot()` finds the region, `load_firmware()` copies it to DRAM
   (through 0xC0_0420_0000, i.e. straight to DRAM), the stub's probe reads the
   first 8 bytes at the entry (expect `0x4942534f0800006f` = `j _start_real` +
   "OSBI"), prints `[MAXION] jumping to 0000008004200000` and OpenSBI prints its
   banner on ttyUSB3 followed by `Hello from S-mode on the ET-SoC-1 Maxion`.
   OpenSBI keeps the SP-programmed UART divisor (`current-speed = <0>` in the
   DTS) because 25 MHz / 16 / 115200 is not an integer (the SP uses the DW
   fractional divisor DLF).

Why 0x80_0420_0000: it is 2 MB-aligned, inside the 4 MB "SP DM scratch" region
(0x80_0400_1000.., `SP_DM_SCRATCH_REGION_BEGIN`) which the ET stack only uses
during a firmware update, it is BAR0 offset 0x1FF000 for the host (phase C), it
does not overlap minion code/data (< 0x80_0400_0000) nor the trace buffers
(>= 0x80_0440_1000). For a kernel use the host-managed DRAM above
0x80_0580_1000 (`HOST_MANAGED_DRAM_START`) or 0x81_0000_0000 and carve it out of
what the SP advertises to the host in `DIR_Generic_Attributes_Init()`.

### Phase C - iterate without reflashing (host-staged images)
* The stock `et-driver` already exposes `ETSOC1_IOCTL_FW_UPDATE`, which copies a
  user buffer into the scratch region (BAR0 + 0) without telling the SP anything;
  staging `fw_payload.bin` at scratch offset 0x1FF000 (prefix with zeros, or
  mmap `/sys/bus/pci/devices/.../resource0` directly) puts it at
  0x80_0420_0000.
* Add `DM_CMD_MAXION_BOOT {entry, dtb, hartmask, flags}` (next free id is 74,
  taken by local patch 0003 -> use 75; template: that patch) handled in
  `command_dispatcher.c`: `Maxion_Reset_Warm_Core_Assert()`,
  `Maxion_Set_Boot_Params(...)`, `Maxion_Clear_Boot_Status()`,
  `Maxion_Reset_Warm_Core_Release()`, reply with the mailbox status after a
  delay (reuse `Maxion_Report_Boot_Status()`), plus `DM_CMD_MAXION_STATUS`.
  A host tool can be modelled on `work/et-dev/host/et-pvt-top` (speaks
  `ETSOC1_IOCTL_PUSH_SQ/POP_CQ` directly).
* Caveats: (a) OpenSBI's `plic_cold_irqchip_init()` zeroes the priority of all
  41 PU PLIC sources; harmless at phase A/B time (the Master Minion registers
  its sources - PCIe message 33, PU timers - later), but a re-boot of the Maxion
  while the MM runs would kill MM interrupts -> patch OpenSBI to skip the
  priority reset (or drop the PLIC node from the DTB until Linux). Linux's PLIC
  driver only touches its own contexts' enables/thresholds and the priorities
  of sources it uses; keep UART1 (15) and friends Maxion-only.
  (b) After the host rewrote DRAM, stale lines may sit in the I/O-shire L2 and in
  L3 from the previous run: boot from the 0xC0 alias (L3 bypass) and/or have
  the SP re-run `Maxion_Shire_Cache_Partition()`/flush before release.
  (c) The "warm" re-boot keeps the uncore/L2/PLL state; a cold reset
  (`rm_max_cold`) requires the whole `Maxion_Init()` again.

### Phase D - Linux (single core first)
* Kernel: `rv64imafdc`, Sv39 (Sv48 if `misa`/satp probing says so), `console=ttyS0`
  (`8250_dw`, DLF-capable) and `earlycon=sbi` (an `earlycon=uart8250,...`
  would reprogram an integer divisor), 2 MB aligned load address, FW_JUMP or
  FW_PAYLOAD. DTS: `etsoc1-maxion.dts` + a real `memory@` node, other PU
  peripherals (I2C/SPI/I3C/GPIO/eMMC/USB are in the PU space but are shared
  resources - the PRM says the eMMC and USB are for the Maxion/MM).
* 1 CPU + `MAXSHIRE_DEFEATURE_PROBES = 1` because of errata 3.33; then try SMP.
* Memory coexistence: either run without the ET compute runtime, or reserve a
  DRAM range in the SP (shrink what `DIR` advertises as host-managed DRAM) and
  pass only that in the DT.
* mtime rate, hart ids, PLIC contexts are all confirmed in phase A/B.

## 7. What is in this tree now (prototype, compiles, not yet run)

* `src/Maxion/Bootrom/bootrom.S` - new stub (1180 bytes). Contract with the SP
  documented at the top of the file: parameter block at boot RAM + 0x1F80
  (magic/entry/dtb/hartmask/flags/probe), status in the mailbox (stage and
  mhartid per slot, trap record, misa/mvendorid/marchid/mimpid/mtime, probe
  value). Primary hart = `mhartid & 3 == 0`. 32-bit UART register accesses,
  `IER=0` so `LSR.THRE` means "transmitter empty" (the SP leaves PTIME on, which
  inverts the meaning of that bit).
* `driver/maxion_configuration.c`: `Maxion_Set_Boot_Params()`,
  `Maxion_Clear_Boot_Status()`, `Maxion_Read_Mtime()`,
  `Maxion_Load_Next_Stage()` (only if a `MAXION_BL1` region exists in the active
  partition), `Maxion_Report_Boot_Status()`, `Maxion_Boot(hartmask, flags)`.
  `main.c` calls `Maxion_Boot(0x1, 0)` (only hart 0 enters the next stage).
* `driver/reset.c`: assert-side fixes, debug reset helpers.
* `services/firmware_loader.c` + `key_derivation_data.h`: MAXION_BL1 case.
* `src/Maxion/opensbi/`: `etsoc1-maxion.dts`, `payload_hello.S`,
  `build-opensbi.sh` (tested with OpenSBI master 6ad246a + gcc 11.4
  riscv64-linux-gnu: `fw_payload.bin` 590 KB, `maxion_bl1.img` 322 KB).

Build check used (same container as `work/et-dev/bin/et-build`):
```
docker run --rm -v $SRC:/src -v /opt/et:/opt/et -v $B:/build -w /build/device-bootloaders et-builder:24.04 \
  bash -c 'cmake <DEVARGS from et-dev/build-deps.sh> /src/device-bootloaders && make -j maxion_boot_rom ServiceProcessorBL2_linux.bin'
```
The linux BL2 ELF (text+data ~419 KB) fits the 479 KB SP_BL2 flash slot.

## 8. Debug aid worth adding next: SP as a Maxion debugger

The debug module's DMI registers are memory mapped for the SP (PRM table 15-5):
`dmcontrol` 0x40, `dmstatus` 0x44, `hartinfo` 0x48, `abstractcs` 0x58,
`command` 0x5C, `data0` 0x380 (+ progbuf 0x340, haltsum0 0x100). After
`Maxion_Reset_Debug_Release()`: write `dmactive=1`, `haltreq=1 | hartsel`, wait
`allhalted`, then abstract "access register" commands read `dpc`, `mcause`,
`mstatus`, GPRs, and `resumereq` continues. That turns "stage 0, nothing on the
UART" into a precise diagnosis without a JTAG probe. Errata 3.6: single-step
needs serialize-all mode (`R_MX_FEATURE_CTL*`).

## 9. Open questions answered by the first run

| question | reported by |
|---|---|
| CLINT mtime frequency (`timebase-frequency`) | SP: "mtime advanced by N ticks in 1000 ms" |
| ISA (F/D/C/S/U present?), vendor/arch/imp ids | stub banner + SP `misa=` line |
| hart ids 0..3 or something else | SP `mhartid [0..3]` |
| Is PU UART1 == ttyUSB3, does the Maxion reach it | banner / TRAP record |
| Does the Maxion see what the SP wrote to DRAM | `probe value` (expect "OSBI" header) |
| Are the 1 s delay and 115200 right | banner timing/garbling |

## Appendix A - OpenSBI build flags used
```
make PLATFORM=generic CROSS_COMPILE=riscv64-linux-gnu- PLATFORM_RISCV_XLEN=64 \
     PLATFORM_RISCV_ISA=rv64imac_zicsr_zifencei PLATFORM_RISCV_ABI=lp64 \
     FW_TEXT_START=0x8004200000 FW_DYNAMIC=n FW_JUMP=n FW_PAYLOAD=y \
     FW_PAYLOAD_OFFSET=0x80000 FW_PAYLOAD_PATH=payload_hello.bin \
     FW_FDT_PATH=etsoc1-maxion.dtb FW_PAYLOAD_FDT_OFFSET=0x100000
```

## Appendix B - references
* `work/et-man/ET Programmer's Reference Manual.pdf` ch. 15 (Maxion subregion
  tables 15-3..15-5, PLIC 15-8, UART1 15-16, CRU/MISC 15-49/15-50, DRAM 15-96..99)
* `work/et-man/ET Preliminary Datasheet Rev 1.0.pdf` 2.2.7, 2.5.2, 2.6, 6.4.2, 6.6.2
* `work/et-man/ET-SoC Errata.pdf` chapter "Maxion and IOShire", 7.1
* `work/et-boards/et-soc1-pcie/dev-card-v3.pdf` (block diagram: UART 2/3 -> FT4232H)
* `etsoc-hal/include/hwinc/hal_device.h`, `sp_cru_reset.h`, `sp_cru.h`, `sp_misc.h`,
  `etsoc_hal/inc/pu_plic.html`, `sp_pu_main_regbus.h` (Maxion NoC address maps)
* `et-common-libs/include/system/layout.h`, `etsoc_ddr_region_map.h`
