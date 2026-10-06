# OpenSBI for the ET-SoC-1 Maxion cores

See `device-bootloaders/doc/Maxion/MaxionBringup.md` for the whole story.

* `etsoc1-maxion.dts` - device tree for OpenSBI's generic platform (and later
  Linux): 4 Maxion harts, CLINT @0x0200_0000, PU PLIC @0x1000_0000 (contexts
  2..9 belong to the Maxions), PU UART1 @0x1200_7000 as console, 2 MiB of DRAM
  at 0x80_0420_0000. `timebase-frequency` and `riscv,isa` are placeholders
  until the boot stub / SP report has been read on real silicon.
* `payload_hello.S` - tiny S-mode payload that prints through the SBI console
  (legacy putchar + DBCN) and parks; proves M->S switch + ecall handling.
* `build-opensbi.sh [opensbi-src] [out-dir]` - builds the DTB, the payload and
  OpenSBI `fw_payload` for `FW_TEXT_START=0x8004200000`. Needs a cross
  compiler whose linker supports PIE (`gcc-riscv64-linux-gnu` from Ubuntu is
  fine; the /opt/et bare-metal toolchain is not), `dtc`.

Turning the result into a flash image region:

    et-dev/bin/et-mkimage maxion out/fw_payload.elf out/maxion_bl1.img
    # flash template: { "id" : "MAXION_BL1", "file" : "out/maxion_bl1.img" }

SP BL2 (linux variant) loads the `MAXION_BL1` region into DRAM at boot
(`Maxion_Boot()`), the boot stub jumps to its entry with a0 = hartid, and
OpenSBI prints on PU UART1 (ttyUSB3 on the PCIe dev card's FT4232H).
