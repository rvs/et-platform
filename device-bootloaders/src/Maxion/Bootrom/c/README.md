# Maxion boot stub in C (prototype)

This directory reimplements `../bootrom.S` with a small assembly entry and C
for the rest. It keeps the same memory contract: the parameter block,
mailbox, UART banner, wake protocol and handoff registers are unchanged (see
`doc/Maxion/MaxionBringup.md`). `bootrom.S` remains the default image. Configure
with `-DMAXION_BOOTROM_C=ON` to embed this one in SP BL2 instead.

This version has run only in tests, not on silicon.

## Split

`entry.S` holds the code that can't be C:

- `_start` installs `mtvec`, masks interrupts and sets up a per-hart stack.
  Registers are undefined at reset.
- It calls `stub_pre_dret()`, which only writes mailbox markers, then writes
  `dcsr`/`dpc` and runs `dret`. Harts start in debug mode, and a trap before
  `dret` hangs the core because the debug ROM is held in reset.
- The 256-byte aligned trap vector resets the stack, since the trap may have
  come from a bad stack pointer, and tail-calls `stub_trap()`.

`stub.c` does the rest: ID registers and banner, probe, secondary wake loop,
handoff and trap report. `stub_hw.h` holds all hardware access: CSRs, `wfi`,
fences, volatile 32-bit mailbox stores and the final jump. The host tests
replace it.

## Build constraints

- Memory: each hart slot gets a 512-byte stack in
  `[0x11780, 0x11F80)`, just below the parameter block. The stub image must end
  below `0x11780`. `stub.ld` checks this and rejects any `.data` or `.bss`. All
  harts run the same code at once, and nothing initializes writable data.
- ISA: `-march=rv64imac_zicsr_zifencei`. `mstatus.FS` is off, so the image
  must not contain FP instructions.
- No library code: `-ffreestanding -fno-builtin
  -fno-tree-loop-distribute-patterns -nostdlib` keep the compiler from
  calling `memset`/`memcpy`. No `__global_pointer$` is defined, so there is no
  gp relaxation.
- Stack: `-Wstack-usage=256` bounds each function. The deepest path uses
  56 bytes in the emulator tests.

## Tests

```
test/run.sh [BUILD_DIR/src/Maxion/Bootrom]
```

- `test/host_test.c` runs `stub.c` on the host against a fake machine. It
  checks the mailbox fields and marker order, the exact UART text, quiet and
  invalid parameters, wake rechecks and `msip` clears, handoff registers, and
  nested traps.
- `test/emulate.py` needs the `unicorn` Python package. It runs the built
  `bootrom.S` and C images on a RISC-V emulator with modeled boot RAM,
  mailbox, UART and CLINT. For each scenario it requires identical traces of
  device accesses, UART output, `wfi`, `dret`, traps and handoffs. It also
  checks that mailbox accesses are 32 bits wide and that boot RAM writes stay
  inside the hart's own stack slot.
