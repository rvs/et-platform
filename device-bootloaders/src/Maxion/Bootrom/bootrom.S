//******************************************************************************
// Copyright (c) 2025 Ainekko, Co.
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------

//========================================================================
// ET-SoC-1 Maxion boot stub
//========================================================================
// Runs from the 8 KiB Maxion boot RAM (R_MX_ROM, 0x0_0001_0000, linked with
// -Ttext=10000).  SP BL2 copies this code into the RAM
// (Maxion_Initialize_Boot_Code), fills in the parameter block below
// (Maxion_Set_Boot_Params) and then releases rm_max_warm.core_rstn; all four
// Maxion harts start fetching at the reset boot vector (R_MX_ROM).
//
// What it does:
//   * installs a trap vector FIRST (erratum: mtvec resets to 0 == MMIO hole)
//   * every hart records "alive" and its mhartid in the Maxion->SP mailbox
//     (slot = mhartid & 3, so the stub also works if the ids are not 0..3)
//     and LEAVES DEBUG MODE with dret (the cores reset into debug mode, where
//     any exception hangs -- see step 2a)
//   * the primary hart (mhartid & 3 == 0) records misa/mvendorid/marchid/
//     mimpid/mtime in the mailbox,
//     prints a banner on PU UART1 (0x12007000 == FT4232H channel "UART 3",
//     115200 8N1, already programmed by SP BL2), writes the legacy
//     0xDEADBEEF "I booted" marker, optionally reads one 64-bit word from
//     a probe address (DRAM visibility test, plus amoadd/lr-sc checks),
//     optionally runs a CSR/trap self-test, and then
//   * jumps to the next stage (OpenSBI, ...) with the usual RISC-V boot
//     contract: a0 = mhartid, a1 = DTB address, a2 = parameter block.
//     Harts whose bit in P_HARTMASK is clear (or when P_ENTRY == 0) park.
//   * any trap: cause/epc/tval are written to the mailbox and printed, then
//     the hart parks -> the SP can always report what went wrong, even when
//     the UART path does not work.
//
// Parameter block (written by the SP, boot RAM + 0x1F80), all u64 LE:
//   +0x00 magic      "MXBOOTP1" (0x3150544F4F42584D); block ignored otherwise
//   +0x08 entry      next-stage entry physical address, 0 = none
//   +0x10 dtb        value passed in a1 (0 when the DTB is embedded)
//   +0x18 hartmask   bit i set: hart with (mhartid & 3) == i may jump to entry
//                    (secondaries sleep in wfi: write CLINT msip[i] to wake them)
//   +0x20 flags      bit 0: quiet (no banner)
//                    bit 1: run the CSR/trap self-test (results at mailbox +0x120)
//                    bit 2: do NOT dret out of debug mode (diagnostics only, see 2a)
//   +0x28 probe      if != 0: the primary hart loads 8 bytes from here before jumping
//
// Mailbox R_PU_MBOX_MX_SP (0x0_3000_0000), written by the harts, u32/u64 LE:
//   +0x000 u32 0xDEADBEEF when the primary hart got through its banner (legacy marker)
//   +0x008 u64 hart_stage[4]   1 = alive, 2 = banner done, 3 = jumped  (slot = mhartid & 3)
//   +0x028 u64 hart_id[4]      raw mhartid of the hart in each slot
//   +0x048 u64 trap_hart, +0x50 mcause, +0x58 mepc, +0x60 mtval, +0x68 count
//   +0x0B0 u64 amoadd.w(0) result on the probe word, +0xB8 lr/sc result
//   +0x0F0..0xFF  not written by the stub: the next stage may put progress markers here
//   +0x080 u64 probe value, +0x88 misa, +0x90 mvendorid, +0x98 marchid,
//   +0x0A0 mimpid, +0x0A8 mtime (CLINT 0x0200_BFF8) at boot
//
// The whole thing is written without a stack (no RAM is assumed to work).
// Register conventions inside this file:
//   s0 = mhartid, s1 = mailbox base, s2 = parameter block, s3 = UART base

        .equ MX_PARAM,          0x11F80
        .equ P_MAGIC,           0x00
        .equ P_ENTRY,           0x08
        .equ P_DTB,             0x10
        .equ P_HARTMASK,        0x18
        .equ P_FLAGS,           0x20
        .equ P_PROBE,           0x28
        .equ MX_PARAM_MAGIC,    0x3150544F4F42584D

        .equ MBOX,              0x30000000
        .equ MB_MAGIC,          0x000
        .equ MB_STAGE,          0x008
        .equ MB_HARTID,         0x028
        .equ MB_TRAP_HART,      0x048
        .equ MB_TRAP_CAUSE,     0x050
        .equ MB_TRAP_EPC,       0x058
        .equ MB_TRAP_TVAL,      0x060
        .equ MB_TRAP_COUNT,     0x068
        .equ MB_PROBE,          0x080
        .equ MB_MISA,           0x088
        .equ MB_MVENDORID,      0x090
        .equ MB_MARCHID,        0x098
        .equ MB_MIMPID,         0x0A0
        .equ MB_MTIME,          0x0A8
        .equ MB_AMO,            0x0B0   // amoadd.w result on the probe word
        .equ MB_LRSC,           0x0B8   // [63:32] sc.w result, [31:0] lr.w value
        .equ MB_MTVEC,          0x0C0   // mtvec read back after writing &trap_entry
        .equ MB_TRAP_SEEN,      0x0C8   // 0x7 as soon as trap_entry is reached (any trap)
        .equ MB_DRET,           0x0D0   // u32[4] per hart slot: 0xD1 before dret, 0xD2 after it
        .equ MB_CSRTEST,        0x120   // 16 B per csr_test_table entry (see step 5b)
        // 0x0F0..0x0FF: free for the next stage (OpenSBI progress markers)

        .equ UART1,             0x12007000  // DW_apb_uart, 32-bit regs, stride 4
        .equ UART_THR,          0x00
        .equ UART_IER,          0x04
        .equ UART_LSR,          0x14
        .equ UART_LSR_THRE,     0x20

        .equ MX_CLINT,          0x02000000  // R_MX_CLINT: msip[4] @+0
        .equ MX_MTIME,          0x0200BFF8  // R_MX_CLINT + 0xBFF8

// store the 64-bit value in \reg at \off(\base) as two 32-bit stores
// (the mailbox SRAM is only known to work with 32-bit accesses)
        // one CSR-probe self-test entry (see step 5b): s11 -> 16-byte result slot
        .macro  csr_test insn
        li      t0, 1
        st64_32 t0, s11, 0              // started
        li      t4, 0
        .word   \insn                   // csrr t4, csr  (or an illegal word); may trap -> handler
        lw      t0, 0(s11)
        li      t2, 3
        beq     t0, t2, 1f              // trapped: handler already stored 3 + mcause
        st64_32 t4, s11, 8
        li      t0, 2
        st64_32 t0, s11, 0              // done, no trap
1:
        addi    s11, s11, 16
        .endm

        .macro  st64_32 reg, base, off
        sw      \reg, \off(\base)
        srli    t6, \reg, 32
        sw      t6, (\off + 4)(\base)
        .endm

        .section .text.init
        .option  norvc
        .globl   _start

_start:
        li      s11, 0                  // no expected trap (registers are undefined at reset)
        // 1. trap vector before touching anything else
        la      t0, trap_entry
        csrw    mtvec, t0
        csrw    mie, zero
        csrci   mstatus, 0x8            // MIE = 0
        csrr    s0, mhartid
        li      s1, MBOX
        li      s2, MX_PARAM
        li      s3, UART1

        // 2. "alive" marker + raw mhartid for this hart (slot = mhartid & 3)
        andi    t2, s0, 3
        slli    t2, t2, 3
        add     t2, t2, s1
        st64_32 s0, t2, MB_HARTID
        li      t0, 1
        st64_32 t0, t2, MB_STAGE

        // 2a. leave debug mode -- every hart.  The Maxion cores come out of
        //     reset IN DEBUG MODE (confirmed on silicon 2026-10-05): dcsr/dpc are
        //     writable, and every exception (ecall, illegal instruction, ...)
        //     hangs the core because debug-mode exceptions vector to the debug
        //     ROM at 0x0, which the SP keeps in reset.  The original cosim stub
        //     did exactly this ("start kernel and exit debug"): dcsr.prv = M,
        //     dpc = where to continue, dret.  After it, traps and OpenSBI work.
        //     Per-hart markers at MB_DRET + 4 * slot: 0xD1 before, 0xD2 after.
        //     Flag bit 2 of a valid parameter block skips it (diagnostics only).
        ld      t0, P_MAGIC(s2)
        li      t1, MX_PARAM_MAGIC
        bne     t0, t1, 1f
        ld      t0, P_FLAGS(s2)
        andi    t0, t0, 4
        bnez    t0, 2f
1:
        andi    t2, s0, 3
        slli    t2, t2, 2
        add     t2, t2, s1              // &MB_DRET[slot]
        li      t0, 0xD1
        sw      t0, MB_DRET(t2)
        li      t0, 0x603               // prv = M (3), stoptime, stopcount (as in the cosim stub)
        csrw    dcsr, t0
        la      t0, 3f
        csrw    dpc, t0
        dret
3:
        li      t0, 0xD2                // we are past dret
        sw      t0, MB_DRET(t2)
2:
        andi    t0, s0, 3
        bnez    t0, secondary

        //------------------------------------------------------------------
        // primary hart (mhartid & 3 == 0)
        //------------------------------------------------------------------
        csrr    t0, misa
        st64_32 t0, s1, MB_MISA
        csrr    t0, mtvec               // what did the core keep of our mtvec write?
        st64_32 t0, s1, MB_MTVEC
        csrr    t0, mvendorid
        st64_32 t0, s1, MB_MVENDORID
        csrr    t0, marchid
        st64_32 t0, s1, MB_MARCHID
        csrr    t0, mimpid
        st64_32 t0, s1, MB_MIMPID
        li      t1, MX_MTIME
        ld      t0, 0(t1)
        st64_32 t0, s1, MB_MTIME

        // parameter block valid?  (s4 = 1 if yes)
        li      s4, 0
        ld      t0, P_MAGIC(s2)
        li      t1, MX_PARAM_MAGIC
        bne     t0, t1, 1f
        li      s4, 1
        ld      t0, P_FLAGS(s2)
        andi    t0, t0, 1
        bnez    t0, banner_done         // quiet
1:
        // 3. banner on PU UART1
        sw      zero, UART_IER(s3)      // PTIME off -> LSR.THRE means "THR empty"
        la      a0, str_banner
        jal     ra, puts
        mv      a0, s0
        jal     ra, puthex
        la      a0, str_misa
        jal     ra, puts
        csrr    a0, misa
        jal     ra, puthex
        la      a0, str_vendor
        jal     ra, puts
        csrr    a0, mvendorid
        jal     ra, puthex
        la      a0, str_arch
        jal     ra, puts
        csrr    a0, marchid
        jal     ra, puthex
        la      a0, str_imp
        jal     ra, puts
        csrr    a0, mimpid
        jal     ra, puthex
        la      a0, str_mtime
        jal     ra, puts
        li      t1, MX_MTIME
        ld      a0, 0(t1)
        jal     ra, puthex
        la      a0, str_crlf
        jal     ra, puts

banner_done:
        // 4. legacy marker + stage 2
        li      t0, 0xDEADBEEF
        sw      t0, MB_MAGIC(s1)
        li      t0, 2
        st64_32 t0, s1, MB_STAGE

        beqz    s4, park                // no parameter block -> nothing more to do

        // 5. optional probe read (DRAM visibility test) + atomics self-test on
        //    the same word: amoadd.w with 0 (non-destructive) must return the
        //    low word of the probe value; lr.w/sc.w storing the value back
        //    must succeed (sc result 0).  Results in the mailbox.
        ld      t0, P_PROBE(s2)
        beqz    t0, 2f
        ld      t1, 0(t0)
        st64_32 t1, s1, MB_PROBE
        amoadd.w t2, zero, (t0)
        st64_32 t2, s1, MB_AMO
        lr.w    t2, (t0)
        sc.w    t3, t2, (t0)
        slli    t3, t3, 32
        li      t4, 0xffffffff
        and     t2, t2, t4
        or      t3, t3, t2              // [63:32] = sc result, [31:0] = lr value
        st64_32 t3, s1, MB_LRSC
        ld      t0, P_FLAGS(s2)
        andi    t0, t0, 1
        bnez    t0, 2f
        la      a0, str_probe
        jal     ra, puts
        ld      a0, P_PROBE(s2)
        jal     ra, puthex
        la      a0, str_eq
        jal     ra, puts
        ld      a0, P_PROBE(s2)
        ld      a0, 0(a0)
        jal     ra, puthex
        la      a0, str_crlf
        jal     ra, puts
2:
        // 5b. trap path + CSR probe self-test (what OpenSBI's hart_detect_features
        //     does with trap-and-skip).  For every entry of csr_test_table the
        //     instruction is executed with s11 = &result; the trap handler
        //     recognises s11 != 0 as an expected trap, records mcause, skips
        //     the instruction (mepc += 4) and returns.  Result layout (16 B):
        //     +0 status 1 = started, 2 = done (no trap), 3 = trapped; +8 value / mcause.
        //     A CSR that hangs the core leaves its entry at "started".
        // (5a, leaving debug mode, happens in step 2a for every hart)
        ld      t0, P_FLAGS(s2)
        andi    t0, t0, 2               // flag bit 1: run the CSR/trap self-test
        beqz    t0, csr_test_done
        li      s11, MBOX + MB_CSRTEST
        // csrr t4, <csr> == 0x00002e73 | (csr << 20).  Order: the one that hung OpenSBI last.
        csr_test 0x00000073                     // 0: ecall from M-mode (mcause 11): does the trap path work at all?
        csr_test 0x00000000                     // 1: defined-illegal instruction (mcause 2)
        csr_test (0x00002e73 | (0xf11 << 20))   // 1: mvendorid (must not trap)
        csr_test (0x00002e73 | (0x306 << 20))   // 2: mcounteren
        csr_test (0x00002e73 | (0x320 << 20))   // 3: mcountinhibit (priv 1.11)
        csr_test (0x00002e73 | (0xda0 << 20))   // 4: scountovf (Sscofpmf)
        csr_test (0x00002e73 | (0xfb0 << 20))   // 5: mtopi (AIA)
        csr_test (0x00002e73 | (0x14d << 20))   // 6: stimecmp (Sstc)
        csr_test (0x00002e73 | (0x30c << 20))   // 7: mstateen0
        csr_test (0x00002e73 | (0x10c << 20))   // 8: sstateen0
        csr_test (0x00002e73 | (0x721 << 20))   // 9: mcyclecfg (Smcntrpmf)
        csr_test (0x00002e73 | (0x7a0 << 20))   // 10: tselect (Sdtrig)
        csr_test (0x00002e73 | (0x747 << 20))   // 11: mseccfg (Smepmp)
        csr_test (0x00002e73 | (0x30a << 20))   // 12: menvcfg (priv 1.12) -- hung OpenSBI
csr_test_done:
        li      s11, 0

        // 6. hand-off
        ld      t0, P_ENTRY(s2)
        beqz    t0, park
        ld      t1, P_HARTMASK(s2)
        andi    t1, t1, 1               // primary hart has slot 0
        beqz    t1, park
        ld      t0, P_FLAGS(s2)
        andi    t0, t0, 1
        bnez    t0, do_jump
        la      a0, str_jump
        jal     ra, puts
        ld      a0, P_ENTRY(s2)
        jal     ra, puthex
        la      a0, str_crlf
        jal     ra, puts
        j       do_jump

        //------------------------------------------------------------------
        // secondary harts: poll the parameter block until released
        //------------------------------------------------------------------
secondary:
        // Sleep in wfi like the original stub did (proven on silicon). The SP
        // (or the primary hart) wakes us through CLINT msip[hartid] after it
        // has written the parameter block; mstatus.MIE stays 0 so the pending
        // software interrupt only ends the wfi, it is never taken.
        li      t0, MX_PARAM_MAGIC
        andi    t3, s0, 3               // our hartmask bit / msip slot
        li      t1, 1 << 3              // mie.MSIE
        csrw    mie, t1
        li      t4, MX_CLINT
        slli    t5, t3, 2
        add     t4, t4, t5              // &msip[hart]
1:
        wfi
        sw      zero, 0(t4)             // clear msip (also harmless if wfi was a nop)
        ld      t2, P_MAGIC(s2)
        bne     t2, t0, 1b
        ld      t2, P_ENTRY(s2)
        beqz    t2, 1b
        ld      t2, P_HARTMASK(s2)
        srl     t2, t2, t3
        andi    t2, t2, 1
        beqz    t2, 1b
        csrw    mie, zero

do_jump:
        li      t0, 3
        andi    t2, s0, 3
        slli    t2, t2, 3
        add     t2, t2, s1
        st64_32 t0, t2, MB_STAGE
        fence
        fence.i
        mv      a0, s0                  // hartid
        ld      a1, P_DTB(s2)           // DTB (0 if embedded in the next stage)
        mv      a2, s2                  // parameter block (ignored by OpenSBI)
        ld      t0, P_ENTRY(s2)
        jr      t0

park:
        wfi
        j       park

        //------------------------------------------------------------------
        // trap handler: record in mailbox, print once, park
        //------------------------------------------------------------------
        .align  8                       // 256 B: safe for any mtvec alignment constraint
trap_entry:
        li      t6, MBOX
        li      t5, 7
        sw      t5, MB_TRAP_SEEN(t6)    // "handler entered" (t5/t6 are scratch everywhere in the stub)
        beqz    s11, 1f
        // expected trap (CSR self-test): record, skip the instruction, resume
        csrr    t0, mcause
        st64_32 t0, s11, 8
        li      t0, 3
        st64_32 t0, s11, 0
        csrr    t0, mepc
        addi    t0, t0, 4
        csrw    mepc, t0
        mret
1:
        li      s1, MBOX
        li      s3, UART1
        csrr    t0, mhartid
        st64_32 t0, s1, MB_TRAP_HART
        csrr    t0, mcause
        st64_32 t0, s1, MB_TRAP_CAUSE
        csrr    t0, mepc
        st64_32 t0, s1, MB_TRAP_EPC
        csrr    t0, mtval
        st64_32 t0, s1, MB_TRAP_TVAL
        lw      t0, MB_TRAP_COUNT(s1)
        addi    t0, t0, 1
        sw      t0, MB_TRAP_COUNT(s1)
        li      t1, 1
        bne     t0, t1, park            // nested trap (e.g. UART itself faults): give up quietly
        sw      zero, UART_IER(s3)
        la      a0, str_trap
        jal     ra, puts
        csrr    a0, mhartid
        jal     ra, puthex
        la      a0, str_cause
        jal     ra, puts
        csrr    a0, mcause
        jal     ra, puthex
        la      a0, str_epc
        jal     ra, puts
        csrr    a0, mepc
        jal     ra, puthex
        la      a0, str_tval
        jal     ra, puts
        csrr    a0, mtval
        jal     ra, puthex
        la      a0, str_crlf
        jal     ra, puts
        j       park

        //------------------------------------------------------------------
        // UART helpers (s3 = UART base).  puts/puthex: link in ra, clobber
        // a0, t3..t6.  putc_raw: char in t4, link in t6.
        //------------------------------------------------------------------
putc_raw:
1:      lw      t5, UART_LSR(s3)
        andi    t5, t5, UART_LSR_THRE
        beqz    t5, 1b
        sw      t4, UART_THR(s3)
        jr      t6

puts:
1:      lbu     t4, 0(a0)
        beqz    t4, 2f
        jal     t6, putc_raw
        addi    a0, a0, 1
        j       1b
2:      ret

puthex:                                 // a0 = 64-bit value -> 16 hex digits
        li      t3, 60
1:      srl     t4, a0, t3
        andi    t4, t4, 0xF
        li      t5, 10
        blt     t4, t5, 2f
        addi    t4, t4, 'a' - 10
        j       3f
2:      addi    t4, t4, '0'
3:      jal     t6, putc_raw
        addi    t3, t3, -4
        bgez    t3, 1b
        ret

str_banner: .asciz "\r\n[MAXION] boot stub, hart "
str_misa:   .asciz " misa="
str_vendor: .asciz " mvendorid="
str_arch:   .asciz " marchid="
str_imp:    .asciz " mimpid="
str_mtime:  .asciz " mtime="
str_probe:  .asciz "[MAXION] probe ["
str_eq:     .asciz "] = "
str_jump:   .asciz "[MAXION] jumping to "
str_trap:   .asciz "\r\n[MAXION] TRAP hart "
str_cause:  .asciz " mcause="
str_epc:    .asciz " mepc="
str_tval:   .asciz " mtval="
str_crlf:   .asciz "\r\n"
