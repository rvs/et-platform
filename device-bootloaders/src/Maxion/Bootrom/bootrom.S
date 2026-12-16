//******************************************************************************
// Copyright (c) 2025 Ainekko, Co.
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------

// SP BL2 loads this stub into the 8 KiB Maxion boot RAM at 0x10000, publishes
// the parameters, then releases core reset. All four harts enter here in debug
// mode. Each hart must execute dret before running code that can take traps:
// the debug exception vector points to a debug ROM that the SP keeps in reset.
//
// Hart slot = mhartid & 3. Slot 0 reports boot status and hands off if enabled.
// Other slots wait for a CLINT software interrupt and check their enables.
// No stack is used.

        // SP boot parameters: little-endian u64; P_MAGIC must equal MX_PARAM_MAGIC.
        .equ MX_PARAM,          0x11F80
        .equ P_MAGIC,           0x00
        .equ P_ENTRY,           0x08    // next-stage PC, or 0 to stay in the stub
        .equ P_DTB,             0x10    // a1 at handoff (0 for an embedded DTB)
        .equ P_HARTMASK,        0x18    // one enable bit per slot
        .equ P_FLAGS,           0x20    // bit 0: quiet; former bits 1 and 2 reserved
        .equ P_PROBE,           0x28    // optional address for a read-only u64 probe
        .equ MX_PARAM_MAGIC,    0x3150544F4F42584D // "MXBOOTP1"
        .equ P_QUIET,           1

        // Maxion-to-SP mailbox: fields are u64 LE unless noted.
        .equ MBOX,              0x30000000
        .equ MB_MAGIC,          0x000   // u32 legacy 0xDEADBEEF marker
        .equ MB_STAGE,          0x008   // [4]: 1=alive, 2=primary banner done/skipped, 3=handoff
        .equ MB_HARTID,         0x028   // [4]: raw mhartid
        .equ MB_TRAP_HART,      0x048
        .equ MB_TRAP_CAUSE,     0x050
        .equ MB_TRAP_EPC,       0x058
        .equ MB_TRAP_TVAL,      0x060
        .equ MB_TRAP_COUNT,     0x068   // low word updated; SP clears the mailbox at boot
        .equ MB_PROBE,          0x080
        .equ MB_MISA,           0x088
        .equ MB_MVENDORID,      0x090
        .equ MB_MARCHID,        0x098
        .equ MB_MIMPID,         0x0A0
        .equ MB_MTIME,          0x0A8
        // 0x0B0..0x0BF: reserved (former atomic probe results)
        .equ MB_MTVEC,          0x0C0   // mtvec readback
        .equ MB_TRAP_SEEN,      0x0C8   // low word set to 7 on trap entry
        .equ MB_DRET,           0x0D0   // u32[4]: 0xD1 before dret, 0xD2 after
        // 0x0F0..0x0FF: left for the next stage
        // 0x120..0x1FF: reserved (former CSR self-test results)

        .equ UART1,             0x12007000  // PU UART1, configured by SP BL2
        .equ UART_THR,          0x00
        .equ UART_IER,          0x04
        .equ UART_LSR,          0x14
        .equ UART_LSR_THRE,     0x20

        .equ MX_CLINT,          0x02000000  // msip[4] at +0
        .equ MX_MTIME,          0x0200BFF8
        .equ MIE_MSIE,          1 << 3
        .equ MSTATUS_MIE,       1 << 3

        // Use only 32-bit accesses to the mailbox SRAM.
        .macro  st64_32 reg, base, off
        sw      \reg, \off(\base)
        srli    t6, \reg, 32
        sw      t6, (\off + 4)(\base)
        .endm

        .macro  print_text label
        la      a0, \label
        jal     ra, puts
        .endm

        .macro  print_hex reg
        mv      a0, \reg
        jal     ra, puthex
        .endm

        .macro  print_csr label, csr
        print_text \label
        csrr    a0, \csr
        jal     ra, puthex
        .endm

        .section .text.init
        .option  norvc
        .globl   _start

_start:
        // Install mtvec before leaving debug mode; its reset value is 0.
        la      t0, trap_entry
        csrw    mtvec, t0
        csrw    mie, zero
        csrci   mstatus, MSTATUS_MIE
        csrr    s0, mhartid
        li      s1, MBOX
        li      s2, MX_PARAM
        li      s3, UART1

        andi    s5, s0, 3               // slot
        slli    s6, s5, 3
        add     s6, s6, s1              // mailbox base + 8 * slot
        st64_32 s0, s6, MB_HARTID
        li      t0, 1
        st64_32 t0, s6, MB_STAGE

        slli    t2, s5, 2
        add     t2, t2, s1              // mailbox base + 4 * slot
        li      t0, 0xD1
        sw      t0, MB_DRET(t2)
        li      t0, 0x603               // dcsr: prv=M, stoptime, stopcount
        csrw    dcsr, t0
        la      t0, after_dret
        csrw    dpc, t0
        dret

after_dret:
        li      t0, 0xD2
        sw      t0, MB_DRET(t2)
        bnez    s5, secondary

        // Record primary-hart status before touching the UART.
        csrr    t0, misa
        st64_32 t0, s1, MB_MISA
        csrr    t0, mtvec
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

        ld      t0, P_MAGIC(s2)
        li      t1, MX_PARAM_MAGIC
        xor     s4, t0, t1              // nonzero if parameters are invalid
        li      s7, 0                   // quiet only if valid parameters request it
        bnez    s4, banner
        ld      s7, P_FLAGS(s2)
        andi    s7, s7, P_QUIET
        bnez    s7, banner_done

banner:
        sw      zero, UART_IER(s3)      // PTIME off: LSR.THRE means THR empty
        print_text str_banner
        print_hex s0
        print_csr str_misa, misa
        print_csr str_vendor, mvendorid
        print_csr str_arch, marchid
        print_csr str_imp, mimpid
        print_text str_mtime
        li      t1, MX_MTIME
        ld      a0, 0(t1)
        jal     ra, puthex
        print_text str_crlf

banner_done:
        li      t0, 0xDEADBEEF
        sw      t0, MB_MAGIC(s1)
        li      t0, 2
        st64_32 t0, s1, MB_STAGE
        bnez    s4, park

        ld      t0, P_PROBE(s2)
        beqz    t0, primary_handoff
        ld      t1, 0(t0)
        st64_32 t1, s1, MB_PROBE
        bnez    s7, primary_handoff
        print_text str_probe
        print_hex t0
        print_text str_eq
        print_hex t1
        print_text str_crlf

primary_handoff:
        ld      t0, P_ENTRY(s2)
        beqz    t0, park
        ld      t1, P_HARTMASK(s2)
        andi    t1, t1, 1
        beqz    t1, park
        bnez    s7, do_jump
        print_text str_jump
        print_hex t0
        print_text str_crlf
        j       do_jump

secondary:
        // MSIE lets a pending msip wake wfi; mstatus.MIE stays disabled, so
        // the interrupt isn't taken. Recheck parameters after each wake.
        li      t0, MX_PARAM_MAGIC
        li      t1, MIE_MSIE
        csrw    mie, t1
        li      t4, MX_CLINT
        slli    t5, s5, 2
        add     t4, t4, t5              // &msip[slot]
1:
        wfi
        sw      zero, 0(t4)
        ld      t2, P_MAGIC(s2)
        bne     t2, t0, 1b
        ld      t2, P_ENTRY(s2)
        beqz    t2, 1b
        ld      t2, P_HARTMASK(s2)
        srl     t2, t2, s5
        andi    t2, t2, 1
        beqz    t2, 1b
        csrw    mie, zero

do_jump:
        li      t0, 3
        st64_32 t0, s6, MB_STAGE
        fence
        fence.i
        mv      a0, s0                  // raw mhartid
        ld      a1, P_DTB(s2)
        mv      a2, s2                  // parameter block (ignored by OpenSBI)
        ld      t0, P_ENTRY(s2)
        jr      t0

park:
        wfi
        j       park

        .align  8                       // 256-byte mtvec alignment
trap_entry:
        // Write status before trying the UART, which can itself trap.
        li      s1, MBOX
        li      t0, 7
        sw      t0, MB_TRAP_SEEN(s1)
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
        bne     t0, t1, park            // don't retry UART after a nested trap
        li      s3, UART1
        sw      zero, UART_IER(s3)
        print_csr str_trap, mhartid
        print_csr str_cause, mcause
        print_csr str_epc, mepc
        print_csr str_tval, mtval
        print_text str_crlf
        j       park

        // puts/puthex clobber a0 and t3..t6. putc_raw uses t6 as its link.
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
