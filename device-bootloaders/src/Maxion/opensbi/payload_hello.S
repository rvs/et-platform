// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025 Ainekko, Co.
//
// Minimal S-mode test payload for OpenSBI FW_PAYLOAD on the ET-SoC-1 Maxion:
// prints a line through the SBI console (legacy extension 0x01, one ecall per
// character, and the Debug Console extension if available) and parks.
// Position independent, no stack, no memory other than the code itself.
        .option nopic                   // la -> auipc/addi (PC-relative), not GOT loads
        .section .text
        .globl _start
_start:
        la      s0, msg
1:      lbu     a0, 0(s0)
        beqz    a0, 2f
        li      a7, 0x1                 // SBI_EXT_0_1_CONSOLE_PUTCHAR
        li      a6, 0
        ecall
        addi    s0, s0, 1
        j       1b
2:      la      a1, msg2                // DBCN: sbi_debug_console_write(num_bytes, lo, hi)
        la      a0, msg2_end
        sub     a0, a0, a1
        li      a2, 0
        li      a7, 0x4442434E          // SBI_EXT_DBCN
        li      a6, 0                   // SBI_EXT_DBCN_CONSOLE_WRITE
        ecall
3:      wfi
        j       3b
msg:    .asciz  "\r\nHello from S-mode on the ET-SoC-1 Maxion (SBI legacy console)\r\n"
msg2:   .ascii  "Hello again via SBI DBCN. Parking.\r\n"
msg2_end:
