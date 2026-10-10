# Maxion clock audit, measured timebase correction and benchmarking prerequisites

Initial read-only audit, October 6, 2026. The user's Linux/UART session was not touched:
no SSH/DM access, PLL writes, reboot, new serial reader or on-card benchmark.
An authorized hardware follow-up on **October 10, 2026** independently validated
the nominal **9,330,000 Hz** CLINT timebase and corrected sleeps after a fresh
boot (section 4). The canonical common DT now uses that value. This source
correction does not retune PLLs or change SP RTOS scheduling; the **1 GHz core**
remains a programmed target, not a measured CPU frequency.

## 1. Correction: the saved firmware programs a 1 GHz core target

The earlier 1.5 GHz answer trusted a misleading macro name.

* `src/ServiceProcessorBL2/include/maxion_configuration.h:15` defines
  `MAXION_PLL_MHZ_1500` as **3**.
* `src/ServiceProcessorBL2/common/main.c` passes that value as the **core** mode.
* `etsoc-hal/include/hwinc/hpdpll_modes_config.h` defines mode **3** as
  **1,000,000,000 Hz**, with a 100 MHz input. Mode **2** is 1.5 GHz.
* The SDK-installed table actually used by the BL2 build,
  `/opt/et/include/esperanto-fw/etsoc_hal/hwinc/hpdpll_modes_config.h`, agrees.
* Uncore mode **28** targets **933,000,000 Hz**, not 933.333 MHz.

`configure_pll()` selects records by the numeric mode and writes the table's
register settings. This is not just an inaccurate descriptive frequency field:
mode 3's frequency-control word is 20 with post-divider 2, giving 1 GHz from a
100 MHz reference. Mode 28's fractional settings give approximately 933.000183 MHz.

The saved deployed image `work/mx-out/flash-maxion-opensbi3.bin` contains the
mode-3 record at offsets `0xb06dc` and `0x2b06dc`, and the mode-28 record at
`0xb1294` and `0x2b1294`. Saved BL2 disassembly passes mode 3 for PLLMX0 and
mode 28 for PLLMX1; matching instruction sequences also occur in that image.
Thus the correction applies to the saved firmware, not just a different source tree.

**These are programmed targets, not a current measured CPU frequency.** No saved
direct readback was found for `cm_max.pll_sel`, PLL frequency-control registers or
lock status. The code has failure paths that leave reference-clock selection,
and `main.c` ignores `Maxion_Init()`'s return value. No logged PLL error is
indirect evidence, not proof of live frequency.

Do not “repair” the macro by changing its value to 2 without a separate,
controlled voltage/frequency validation: that would raise the core target by 50%.

## 2. What happened during the earlier PLL discussion

The October 5–6 conversation and saved logs distinguish discussion from action:

* PLL access errata were reviewed: uncore must be at most 200 MHz for the
  problematic register access path; APB hold-time violations can affect accesses.
  The driver already contains bypass switching, programming retries, DCO
  normalization toggling, LDO kick and lock polling. These were not new session
  edits. Do not poke the PLL registers from the running Linux shell.
* For a hypothetical failure to leave reset, reference-clock bypass was proposed.
  No recorded execution of that diagnostic experiment was found.
* The actual OpenSBI feature-probe hang was narrowed to exception/debug behavior.
  `maxionB4` and `maxionB5` show illegal-instruction/ecall probes hanging; `maxionB6`
  shows working traps after the boot stub sets `dcsr`/`dpc` and executes `dret`.
  This was not a demonstrated PLL lock failure.
* The DT timebase was changed from a placeholder 10 MHz to 3,733,333 Hz based on
  the SP report. That changed software time interpretation, **not the PLLs**.
* A later warm-restart UART repair reinitializes UART1's baud/FIFO state. It is
  not a Maxion PLL retune.

No session change to the Maxion PLL programming routine, or switch from core
mode 3 to mode 2, was found in the recorded work.

## 3. Historical 3,733,333 Hz Linux timebase was miscalibrated

The old “uncore / 250 = 3.733333 MHz” claim must be withdrawn.

The SP calibration prints a supplied interval, not independently measured wall
time. `Maxion_Boot()` calls `vTaskDelay(1000)` and reports that as 1000 ms.
However:

* `external/FreeRTOSConfig/FreeRTOSConfig.h:95–96` assumes a **4 MHz** raw timer
  and 1000 scheduler ticks per second.
* FreeRTOS `port.c` consequently programs **4000 hardware ticks per scheduler tick**.
* `src/ServiceProcessorBL2/driver/timer.c` explicitly distinguishes 4 MHz before
  SP PLL activation from **10 MHz** after the normal 1 GHz SP PLL configuration.
  Its microsecond conversion is updated for the PLL, but the FreeRTOS constant is not.

At a 10 MHz raw SP timer, 1000 scheduler ticks last approximately **0.4 real
seconds**. The saved report of 3,729,534 Maxion ticks in “1000 ms” therefore
corresponds to approximately 9.324 million ticks per real second, not 3.729 MHz;
tick-phase/scheduling/read overhead accounts for the small residual.

The user-provided RTL independently specifies a **divide-by-100** RTC counter in
`ETMaxionSystem`: count 0 through 99, assert the CLINT RTC tick, reset and repeat.
Only the wiring fact and reference are recorded here, not the RTL:

`ioshire/maxshire/maxneigh/maxion/tile/orig/boom.system.TestHarness.ETSoCConfig.v`,
lines 1311106–1311107, 1311587 and 1312610–1312617, relative to the provided RTL
root. `ioshire/maxshire/maxneigh/maxion/maxion.v:162` connects this system clock
to `clock_uncore`.

With the approximately 933 MHz uncore, the expected CLINT rate is therefore
**approximately 9.33 MHz**. The October 6 audit proposed the nominal corrected
DT value **9,330,000**, subject to validation against an independent host clock.
The October 10 measurements below provide that validation.

Saved observations support the factor-of-approximately-2.5 mismatch:

* In `work/logs/mxlinux-user-session.V8uDaC/`, the final boot output at host
  12:30:27.330 PDT reports Linux uptime **4.92**.
* The shell verification output at host 12:30:51.951 says
  `00:01:06 up 1 min`. The first field is time of day, not an exact uptime;
  nevertheless, the uptime has reached at least one minute only about 24.6 host
  seconds after the 4.92-second reading. This corroborates a fast guest clock.
  File timestamps and minute-rounded output are not precision timing instrumentation.
* The same launch requests `settle 2000 ms` but reports DM latency **800796 us**.
  That latency comes from SP `timer_get_ticks_count()` converted to microseconds,
  not the FreeRTOS scheduler-tick assumption.

At the time of the October 6 audit, the common DTS and archived captures contained
**3,733,333**. That initial audit changed documentation/comments only; it did not
change the live kernel, PLLs, FreeRTOS settings or DT property. The common DTS is
now corrected, but historical captures and already-built images are not rewritten
by this source change. Their timestamps, sleep durations, uptime and benchmark
seconds remain miscalibrated. Changing SP scheduling globally is a separate
regression-sensitive task.

The audit proposed this operator-run check from the BusyBox console:

```sh
printf 'START\n'; sleep 30; printf 'END\n'
```

Measure START-to-END using a host clock or stopwatch, **not Linux's `time` command**.
About 12 real seconds would confirm the approximately 2.5x-fast guest clock.
This was a proposed diagnostic, not a result captured by the October 6 audit.
The October 10 follow-up actually measured it (below).

## 4. Measured timebase validation — October 10, 2026

Public evidence from the authorized run is saved under
`/var/lib/shelley/work/mx-packet/hw-20261010.AkGbdi/`. This documentation uses
`boot1-timer-analysis.json`, the `boot*-sleep*.json` files and the public
`boot1-console-summary.log` / `boot2-console-summary.log`; private bootstrap
environments and seed-bearing artifacts are not documentation inputs.

### Raw counter against an independent host clock

Boot 1 still advertised `aclint-mtimer @ 3733333Hz`. Raw time-counter deltas
were compared with independent host-clock request/response intervals, rather
than Linux elapsed seconds. `boot1-timer-analysis.json` records:

| Capture | Samples | Frequency lower / upper bound (Hz) | Midpoint regression (Hz) |
|---|---:|---|---:|
| Initial series | 101 | 9,325,083.01 / 9,334,364.87 | 9,330,271.95 |
| 30-second series | 31 | 9,326,947.97 / 9,332,424.54 | 9,329,903.31 |

**9,330,000 Hz lies inside both intervals.** It is the measured-consistent,
rounded nominal integer rate for the DT property, not a claim of exact physical
frequency on this card or all chips. Request/response latency and host timing
bound the estimate; the midpoint regression is an estimate, not an exact
calibration. The uncore target is 933 MHz, not 933.333 MHz; neither the programmed
target nor these data justify substituting **9,333,333 Hz**.

With the historical DT, `boot1-sleep30.json` records `sleep 30` taking
**11.999485490 host seconds**, a guest/host ratio of **2.500107**. This directly
confirms the fast Linux clock suspected in the October 6 audit.

### Fresh corrected boot and repeated sleeps

Boot 2 used an explicitly overridden **9,330,000 Hz** DT in the private boot
configuration; the public console summary confirms
`aclint-mtimer @ 9330000Hz`. This hardware test preceded the canonical source
change, so it validates the value, not a boot of a subsequently rebuilt
repository image. No private configuration or bootstrap seed is reproduced here.

Host-timed UART START-to-END measurements were:

| Guest sleep | First host elapsed (seconds) | Repeat host elapsed (seconds) |
|---|---:|---:|
| 10 seconds | 9.999616008 | 9.999703895 |
| 30 seconds | 29.998593285 | 29.999689932 |

These are end-to-end UART observations with instrumentation/latency uncertainty,
not precision oscillator metrology. They validate removal of the approximately
2.5x scaling error without claiming zero error or measured core MHz.

The fresh boot also reached **UP/UP** with all three packet identities renewed.
Both directions passed repeated tests for every packet length **1..1500** and
the **256 x 1500-byte** pressure case; the run reported **zero faults**. This
records the tested deployment, not unrestricted packet/OS reliability or
permission to skip bootstrap and ownership checks on another boot.

The canonical `opensbi/etsoc1-maxion.dtsi` now sets
`timebase-frequency = <9330000>` for hello, normal Linux and opt-in packet trees.
The offline `linux/test-dts.py` shared-hardware assertion checks all three
compiled trees against that value. No PLL mode, SP FreeRTOS timing, or binary
baseline is changed. Existing images need a rebuilt DT (and firmware where the
DT is embedded) and a controlled reboot to pick up the source correction.

## 5. Measure clock rate and useful performance separately

### Actual effective core frequency

Use a pinned, CPU-bound native program and measure hardware cycle-count deltas
against independently validated elapsed time:

```text
effective frequency = delta hardware cycles / real elapsed seconds
```

Check for scheduling interference, counter availability, counter enablement and
any multiplexing. Linux 6.12's RISC-V SBI PMU driver controls user counter access;
blindly issuing `rdcycle` can trap, and merely enabling access does not establish
that a counter is counting. Prefer a checked `perf_event_open`/PMU helper or
explicitly verified counter setup, rather than probing PLL registers.

`CLOCK_MONOTONIC_RAW`, `perf stat` elapsed times and shell `time` are not independent
calibration references when Linux's DT timebase is wrong. At a 2.5x-fast guest
clock, even a true 1 GHz core could appear to be about 400 MHz in a naive
cycles/guest-seconds calculation. No core-frequency probe has yet been run.

### Useful CPU throughput: CoreMark

Use EEMBC CoreMark as the first native integer benchmark. Build a static RV64GC
Linux executable with the existing cross-toolchain; record the exact upstream
revision, GCC version, flags, dataset, iterations and context count.

After deploying it and validating/correcting the timebase, run a single context
pinned to each CPU, for example:

```sh
taskset -c 0 ./coremark.exe
taskset -c 1 ./coremark.exe
taskset -c 2 ./coremark.exe
taskset -c 3 ./coremark.exe
```

Require successful CRC validation and at least **10 real seconds** for a
reportable run. Repeat runs and report variability. Then run four contexts
concurrently for aggregate throughput; distinguish that from the single-core
score. CoreMark measures useful work, not MHz, and compiler changes matter.

Upstream primary source: `https://github.com/eembc/coremark`, especially its
README's timing, validation and reporting rules. No CoreMark score, static
benchmark binary deployment, or on-card benchmark execution is claimed here.
