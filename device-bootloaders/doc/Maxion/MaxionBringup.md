# Running code on the ET-SoC-1 Maxion cores (OpenSBI / Linux bring-up)

Status 2026-10-06: **Linux 6.12.112 boots to a BusyBox shell on all four Maxions,
and with `maxcpus=1`. UART1 is interrupt-driven (`ttyS0`); IRQ affinity works on each
CPU and CPU3 hotplug works. OpenSBI `fw_jump`, Image, DTB and initramfs are staged
through BAR0 with no reflash.** See `src/Maxion/linux/README.md` for the build/boot
recipe, exact RTL findings and limits. **High Linux RAM is not reserved from the
host allocator: exclusive card access is mandatory.**

Sections 1-5 retain the hardware study; section 0 records the results and section 6
the progression. Phases A-D are bring-up milestones, not production validation.

**Clock audit correction (October 6):** the misleading `MAXION_PLL_MHZ_1500`
macro selects mode 3, which is **1 GHz** in the actual PLL table and saved firmware.
The recorded DT timebase also came from a mis-scaled SP scheduler interval;
Linux timing appears approximately 2.5x fast. See
[`ClockValidation.md`](ClockValidation.md) before benchmarking. Historical console
captures below remain unchanged and are not calibrated wall-time measurements.

## 0. Results (phases A-D done on the card, 2026-10-05/06)

For the complete Phase D build/boot procedure with captured console output, see
[`LinuxBootWalkthrough.md`](LinuxBootWalkthrough.md).

### 0.1 Phase B reference boot
`~/work/mx-out/flash-maxion-opensbi.bin` (original Phase B image): SP BL2 *linux* variant from
this tree + local patches 0001/0003, minions 0.25.1, plus a `MAXION_BL1` flash region
holding OpenSBI `fw_payload` (generic platform, DTS from `src/Maxion/opensbi/`) with a
tiny S-mode hello payload. At every boot (`logs/maxion-opensbi/`):

```
ttyUSB3:                                                       SP console (ttyUSB1):
[MAXION] boot stub, hart 0 misa=800000000014112d               load_firmware: Loaded MAXION_BL1 firmware.
         mvendorid=5e5 marchid=8000000000000002 mimpid=1       MAXION: MAXION_BL1 image loaded, entry 0x8004200000
[MAXION] probe [0000008004200000] = 4942534f0800006f           MAXION has booted!
[MAXION] jumping to 0000008004200000                           MAXION: hart stage [0..3] = 3 1 1 1
OpenSBI v1.9                                                   MAXION: mhartid [0..3] = 0x0 0x1 0x2 0x3
Platform Name             : Esperanto ET-SoC-1 (Maxion)        MAXION: probe value=0x4942534f0800006f amoadd=0x800006f lr/sc=0x800006f
Platform Timer Device     : aclint-mtimer @ 3733333Hz          MAXION: mtime advanced by 3730191 ticks in 1000 ms
Platform Console Device   : uart8250
Boot HART Priv Version    : v1.11
Boot HART Base ISA        : rv64imafdc
Boot HART ISA Extensions  : zihpm,sdtrig,f,d
Boot HART PMP Count       : 8   (granularity 2 bits, 38 address bits)
Boot HART MHPM Info       : 29 (0xfffffff8)
Boot HART Debug Triggers  : 1 triggers
Boot HART MIDELEG         : 0x222   MEDELEG : 0xb109
Hello from S-mode on the ET-SoC-1 Maxion (SBI legacy console)
Hello again via SBI DBCN. Parking.
```

The host side is unaffected: `/dev/et0_mgmt`/`/dev/et0_ops`, `et-pvt-top`, DM commands and
the SDK tests (`ut_test_devices`, `it_test_code_loading`) all pass with OpenSBI resident.

### 0.1b Phase C: host-staged images, `DM_CMD_MAXION_CTL`, four harts
`et-dev/host/et-maxion` (runs on the card's host, needs the linux BL2 from this tree):
```
et-maxion status                       # reset state, parameter block, stub mailbox
et-maxion boot fw_payload.bin --harts 0xf [--addr 0x8004200000] [--settle 1000] [--flags F]
et-maxion stop | start [--entry A] | write IMG --addr A | wake --harts M | read ADDR LEN
```
`boot` = STOP (cores into warm reset, I/O-shire cache = Maxion L2 written back and
invalidated by the SP through `SC_IDX_COP_SM_CTL` L2_EVICT) -> the image is written through
BAR0 (`/sys/bus/pci/devices/<dev>/resource0_wc`, BAR0 offset 0 == device address
0x80_0400_1000, 28 GiB window, read back and verified) -> START (stub + parameter block
re-installed, cores released, secondaries woken by CLINT msip, report after `settle_ms`).
Typical output (`logs/maxionC5`):
```
stopped (rm_max_warm=0x1), staging 528952 bytes at 0x8004200000
wrote 528952 bytes to 0x8004200000 in 0 ms, read back and verified in 34 ms
started entry=0x8004200000 harts=0xf flags=0x0, settled 1000 ms
status=0 ... rm_max_warm=0xf1 (uncore 1, cores[0..3] 1111, debug 0)
stub:   magic=0xdeadbeef stage[0..3]= jumped jumped jumped jumped  hartid= 0x0 0x1 0x2 0x3  debug-mode exit= dret dret dret dret
ttyUSB3: ... Boot HART ID : 0 ... Hello from S-mode ... sbi_hart_start(hart 1 / hello from secondary hart 1 / ) rc=0 ... (2, 3) All done, parking.
```
Things that had to be solved for this to work:
* **Every hart must `dret`** (the secondaries were parked in debug mode by the first stub
  version); now step 2a of the stub, per-hart markers at mailbox +0xD0.
* **OpenSBI's relocation lottery**: the SP wakes the secondaries while hart 0 is still
  printing its stub banner, a secondary became the cold-boot hart and both wrote to UART1.
  `/chosen/opensbi-config { compatible = "opensbi,config"; cold-boot-harts = <&cpu0>; }`.
* **Shared PU PLIC**: `plic_cold_irqchip_init()` zeroes all 41 source priorities; with the
  Master Minion running that kills its PCIe/timer interrupts. OpenSBI patch
  `opensbi-etsoc1-plic-keep-priorities.patch` (DT property `esperanto,keep-priorities`),
  applied by `build-opensbi.sh`. Verified: `et-sdk-test it_test_code_loading` passes right
  after a Maxion reboot.
* **Stale cache lines across reboots**: the I/O-shire cache is the Maxions' L2 and is not
  reset with the cores; a warm reboot on a freshly host-written image needs it evicted
  before the host writes (dirty lines of the old run would land on the new image).
  Done in STOP, no evict errors in the SP trace over all runs.
* The SP's runtime log goes to the DM trace buffer, not to ttyUSB1:
  `dev_mngt_service -m DM_CMD_SET_DM_TRACE_RUN_CONTROL -t SP:extract` -> `dev0_traces.txt`.

### 0.1c Phase D: Linux, including the interrupt-driven UART

`src/Maxion/linux/` contains the Linux config/patches and initramfs recipe;
`src/Maxion/opensbi/build-opensbi.sh` now also builds `fw_jump`. The Linux launcher
in sibling `et-dev` generates the external DTB, including the actual initrd range:

```
et-dev/bin/et-mxlinux --exclusive
# After boot:
et-dev/bin/et-mxsh -t 3 'uname -a' 'cat /proc/interrupts'
```

Layout: firmware `0x8004200000`, Image `0x8600200000`, DTB `0x860f000000`,
initramfs `0x8610000000`; Linux RAM is `[0x8600000000,0x8640000000)` (1 GiB).
The DTB address above is the host-staged source. The pinned generic `fw_jump`
relocates it to `0x8006400000`, as shown by `Domain0 Next Arg1` in the console.
**Correction to the earlier plan:** this high range is inside the host-managed
allocator. It only avoids small allocations; it is not a carveout. No SDK workload
or OTA may run concurrently. Restore the hello payload after testing, or implement
a real MM/host memory reservation before attempting coexistence.

Findings:
* **PLIC remapping, not missing interrupt wiring:** local RTL `ios_plic.v`
  (`pu_target_idx`, RTLMIN-3266) maps register contexts 0..7 to
  **S0,M0,S1,M1,S2,M2,S3,M3**. Logical target numbers are different. The DT initially
  used those target numbers as context indices, then had M/S reversed. Fixing the
  order gives real UART1 interrupts. No extra interrupt router or UART driver patch
  was required. Full RTL path references are in the Linux README.
* **Do not share UART1 between hvc0 and ttyS0.** Both read its RX FIFO and ttyS0
  changes its divisor. The mixed-driver tests were misleading; the isolated
  `earlycon=sbi console=ttyS0,115200n8 no4lvl` test succeeds. BL2 START now restores
  UART1, which otherwise retains Linux's baud setting across Maxion warm reset.
* **stval/mtval erratum:** the first kernel Oops was a vmalloc stack address
  `ffffffc600060000` reported as `0000ffc600060000`. Trap-entry sign extension fixes
  the missing vmalloc retry. The kernel patch is restricted to a dedicated Maxion
  build, with a matching vendor/arch-specific OpenSBI patch. It is not a complete
  security workaround for noncanonical addresses.
* **Linux also rewrites PLIC priorities at probe.** The keep-priorities DT property
  needs a kernel patch as well as the OpenSBI patch, to preserve SP/MM sources.

Validation: `logs/mxlinux-rtl1` (SMP, UART IRQ affinity on all CPUs, CPU3 hotplug),
`logs/mxlinux-single` (one CPU), `logs/mxlinux-smp-clean` (clean source rebuild with
only required patches, four pinned loops, 64 MiB random-file checksums agree on all
CPUs). No persistent storage, DMA, networking, Sv48 or extended stress is claimed.
Resident flash `flash-maxion-opensbi3.bin` contains the restart-safe BL2 and hello
payload; Linux is host-staged, not flashed.
After testing, a host-staged hello was restored (`logs/mxlinux-restore-staged`) and
PVT/code-loading tests passed. Warm `START entry=0` from flash failed after Linux
(`mcause=2` at `0x80042003f6`, cause not yet established); use a complete
host-staged `fw_payload.bin` for recovery, not that flash-reload path.

### 0.2 Facts established on silicon
| item | value |
|---|---|
| Maxion console | PU UART1 0x1200_7000 == **ttyUSB3** of the dev card's FT4232H (115200 8N1 as left by SP BL2, DW fractional divisor) |
| reset vector | `MAX_RESET_BOOT_VECTOR` reads 0x10000: the SP ROM programs it; the cores fetch from the boot RAM |
| hart ids | 0,1,2,3 (`mhartid`); all four run the stub, the SP sees all four in the mailbox |
| CPU ids | misa 0x800000000014112d = **rv64imafdc + S + U**, mvendorid 0x5e5, marchid 0x8000000000000002, mimpid 1 |
| privileged spec | 1.11 (`mcounteren`, `mcountinhibit` exist; `menvcfg`, `mstateen*`, `stimecmp`, `mtopi`, `scountovf`, `mcyclecfg`, `mseccfg` trap as illegal) |
| PMP | 8 entries, 4-byte granularity, 38 address bits; 29 HPM counters; 1 debug trigger (`tselect` ok) |
| CLINT mtime | Historical DT value 3,733,333 came from an incorrectly scaled RTOS interval. RTL divides uncore by 100: approximately 9.33 MHz is expected at the 933 MHz uncore target; see `ClockValidation.md` before interpreting elapsed time. |
| DRAM | the Maxion reads what the SP wrote through the 0xC0 alias (probe = OpenSBI header); `amoadd.w` and `lr.w/sc.w` on cached DRAM work |
| **debug mode** | **the cores leave reset in debug mode.** `dcsr`/`dpc` are writable, interrupts are masked and every exception (`ecall`, illegal instruction, unimplemented CSR) hangs the core: debug-mode exceptions go to the debug ROM at 0x0 whose module the SP keeps in reset (`rm_max_warm.debug_rstn = 0`). `dcsr.prv = M; dpc = continuation; dret` fixes it; the original cosim stub did exactly that ("start kernel and exit debug"). Found with the stub's CSR/trap self-test (`MAXION_BOOT_FLAG_CSR_TEST`) after OpenSBI hung in `hart_detect_features()` at the first CSR that must trap (`menvcfg`). |
| PU PLIC sharing | OpenSBI and Linux need keep-priorities patches to avoid rewriting SP/MM sources on Maxion restart. Address contexts 0..7 = S0,M0,...,S3,M3; MM = 32/33, SP = 64/65. |
| MAXION_BL1 flash region | accepted by the OTA path (`verify_image_regions`), scanned by BL2, loaded by `load_firmware()`; 316 KB region appended as region 22 of each partition |
| SBI HSM | `hart_start` of harts 1..3 from the S-mode payload works (OpenSBI's software HSM, harts wait in `sbi_hsm_hart_wait` on an IPI) |
| I/O-shire cache ops | `SC_IDX_COP_SM_CTL` L2_EVICT on banks 0..3 of shire 254 from the SP: goes idle within the poll window, no errors |
| BAR0 | 32 GiB prefetchable, maps device 0x80_0400_1000 .. 0x87_0400_2000 (`DRAM_MEMMAP_*`); writes through `resource0_wc` land in DRAM as the Maxion reads it (528 KB staged + verified in ~35 ms) |

### 0.3 Recipe
```
# 1. OpenSBI + payload (needs gcc-riscv64-linux-gnu, dtc; OpenSBI master/v1.9 source)
device-bootloaders/src/Maxion/opensbi/build-opensbi.sh /path/to/opensbi out
#    optional while bringing things up: apply opensbi-etsoc1-progress-markers.patch to OpenSBI first
#    (progress markers + last probed CSR land in the mailbox, SP prints "next stage marker=")
# 2. SP BL2 linux variant (docker et-builder:24.04, see et-dev/bin/et-build --full / build-deps.sh)
# 3. flash image: base + minions + linux BL2 + MAXION_BL1 (region is added to both partitions if absent)
et-dev/bin/et-mkflash --bl2 <build>/ServiceProcessorBL2_linux.elf --maxion out/fw_payload.elf \
                      --zero-counters -o ~/work/out/flash-maxion.bin
# 4. OTA + reset + capture of ttyUSB1/2/3 (runs et-host-up on soc5 before and after)
et-dev/bin/et-ota ~/work/out/flash-maxion.bin ~/work/logs/maxion
# 5. from then on, no reflash needed: stage + reboot from the host while capturing ttyUSB3 here
scp out/fw_payload.bin root@esperanto-soc5:/root/ && et-dev/bin/et-mxrun ~/work/logs/mx 10 boot /root/fw_payload.bin --harts 0xf
```
`Maxion_Boot(hartmask, flags)` in BL2 (`driver/maxion_configuration.c`) does the rest at every
boot: stub + parameter block into the boot RAM, `MAXION_BL1` into DRAM, core release, status
report. Flags: `MAXION_BOOT_FLAG_QUIET`, `_CSR_TEST`, `_NO_DRET`, `_SET_BOOT_VECTOR`.

### 0.4 Things learned the hard way
* After every card reset run `et-host-up` on soc5 before any DM command; otherwise the
  firmware update "succeeds" on the host without reaching the device (`et-ota` does it).
* `et-imgcheck` had the golden dump's slot sizes hardcoded (417792 B for SP_BL2); base-v2
  reserves 479232 B. `et-mkflash` now takes the slot from the base image (the linux BL2 image
  is 422 KB).
* A freestanding payload assembled with the default (PIC) options turns `la` into GOT
  loads of link-time addresses: use `.option nopic` / `-fno-pie`.
* The old `Maxion_Reset_Cold_Assert()`/`Maxion_Reset_Warm_Uncore_Assert()` cleared the wrong
  bits (fixed); `Maxion_Reset_Warm_Uncore_Release()` still writes the whole register (keeps
  the debug module in reset - which is what makes debug-mode exceptions fatal).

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
  | R_PU_PLIC | 0x1000_0000 (32M) | shared PU PLIC, 41 sources (UART1 = 15). Logical targets: 0/1 SP, 2+2n/3+2n Maxion M/S, 10/11 Minion. **Register contexts differ:** Maxion S/M = 2n/2n+1, Minion S/M = 32/33, SP = 64/65 (section 0.1c) |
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
  * PLLMX0 = core PLL (**mode 3 = 1 GHz**, despite the `MAXION_PLL_MHZ_1500`
    macro name; mode 2 is 1.5 GHz), PLLMX1 = uncore PLL (mode 28 = 933 MHz),
    programmed through the same HPDPLL code as the SP PLLs. Errata 3.26: the PLL
    registers are only accessible while the uncore runs <= 200 MHz (the main
    programming path switches to bypass first; this is not proof that every
    later status/cleanup access is safe). Errata 7.1: APB hold-time violations on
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
0x3000_0000 and spin in `wfi`. The `dret` after the spin is dead code. (The study
first took the debug-CSR writes for co-simulation leftovers; phase B showed the
opposite: the cores really reset into debug mode and the `dcsr`/`dpc`/`dret` sequence
is the one thing a boot stub must do. Section 0.2.) Intent visible in the addresses: M-mode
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
   the default WARNING log level). That is indirect evidence only, not a live
   lock/frequency readback. The actual selected table modes target 933 MHz
   uncore / **1000 MHz core**, not 1500 MHz; see `ClockValidation.md`.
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

(Numbers are the ones used in the body of the errata document, where the Maxion/IOShire
chapter is 3; the table of contents numbers it 2.)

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
* 3.26/7.1 PLL register access constraints (the SP code contains workarounds;
  do not infer a verified live frequency or safe arbitrary register access).
* 3.24/3.32 mtval/stval sign extension at bit 48 - cosmetic.
* 3.1/3.4 undefined addresses in the Maxion space hang or misbehave - don't.

## 6. The plan

Phases A and B are done (section 0). What follows is the original plan, with the
outcome noted; C and D are next.

### Phase A - banner on PU UART1 (no new image, this tree) -- DONE 2026-10-05, first try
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

### Phase B - OpenSBI from flash (`MAXION_BL1` region) -- DONE 2026-10-06 (after the debug-mode finding)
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
the MM/ops host-managed memory range advertised to the host (see
`MM_Config_Init()` and its DIR memory-region setup).

### Phase C - host-staged images -- DONE 2026-10-06 (section 0.1b)

Implemented as `DM_CMD_MAXION_CTL` (75), STATUS/STOP/START/WAKE. STOP asserts core
warm reset and evicts the four I/O-shire L2 banks **before** the host writes through
BAR0. START reinstalls the stub/parameters and wakes the selected harts. Shared PLIC
priority preservation is required on every restart. The full uncore/PLL setup stays
resident; a cold reset still requires `Maxion_Init()`.

### Phase D - Linux single-core/SMP -- DONE 2026-10-06 (section 0.1c)

See `src/Maxion/linux/README.md`. Tested: Linux 6.12.112, static BusyBox 1.37.0,
Sv39 (`no4lvl`), one/four CPUs, SBI timers/IPIs, interrupt-driven UART1, CPU affinity
and hotplug. OpenSBI `fw_jump` uses the external host-staged DTB; it does **not**
embed the hello DTB in the Linux boot path.

Next: explicitly reserve RAM in the MM/host-advertised allocator before concurrent
SDK use, audit remaining hardware errata and extend stress tests, then add storage
or networking only with a checked DMA/coherency/memory-ownership design. No DMA32
RAM is supplied by this test DT; allocation warnings are expected and DMA devices
are not supported by this bring-up.

## 7. What is in this tree now (run on the card, see section 0)

* `src/Maxion/Bootrom/bootrom.S` - bring-up stub. Contract with the SP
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
  `main.c` calls `Maxion_Boot(0xF, 0)` (all four harts enter the next stage).
  `Maxion_Start()` additionally restores PU UART1 before releasing the cores.
* `driver/reset.c`: assert-side fixes, debug reset helpers.
* `services/firmware_loader.c` + `key_derivation_data.h`: MAXION_BL1 case.
* `src/Maxion/opensbi/`: `etsoc1-maxion.dtsi`, hello DTS/payload, required
  patches and `build-opensbi.sh` (`fw_payload` and `fw_jump`, OpenSBI 6ad246a).
* `src/Maxion/linux/`: external Linux DTS, kernel config/patches, initramfs and
  tested build/boot instructions.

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

## 9. Open questions answered by the first runs (answers in 0.2)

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
