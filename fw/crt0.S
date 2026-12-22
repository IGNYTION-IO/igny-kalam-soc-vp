// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : crt0.S
// Created     : 2026-11-26
// Description : Firmware startup code.
// =============================================================================
/* Kalam-SoC startup code.
 *
 * Spec v1.2.1 MAP-04 (first fetch at 0x0000_0000), MEM-04 (data memory resets to zero, so .bss
 * needs no clearing loop) and SIM-01 (EXIT); SWIG v1.2 section 3.
 *
 * main's return value goes to EXIT: 0 is a pass, any other value a fail code. On silicon EXIT
 * reads 0 and ignores writes, so the core then parks in the loop below.
 * __stack_top and __kalam_sim_exit come from link.ld and the generated kalam.h.
 */
        .section .text.init, "ax", @progbits
        .globl  _start
_start:
        lui     sp, %hi(__stack_top)            /* stack grows down from the top of DMEM */
        addi    sp, sp, %lo(__stack_top)
        jal     ra, main
        lui     t0, %hi(__kalam_sim_exit)
        sw      a0, %lo(__kalam_sim_exit)(t0)   /* EXIT = main's return value */
1:      jal     zero, 1b                        /* silicon ignores EXIT: park here */
