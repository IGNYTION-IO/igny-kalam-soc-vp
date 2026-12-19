// =============================================================================
// Dr. Kalam Silicon Forge — Kalam-SoC Week 1
// Copyright 2026 Dr. Kalam Silicon Forge
// SPDX-License-Identifier: Apache-2.0 WITH SHL-2.1
// File        : week1_arith.c
// Created     : 2026-12-18
// Description : A focused check of the Week 1 adder (alu_adder) and comparator (br_cmp).
// =============================================================================
/* week1_arith: a focused check of the two Week 1 blocks, through the instructions that use them.
 * Checks: CORE-02 (ADD, SUB), CORE-03 (ADDI), CORE-06 (the six branches). Spec v1.2.1.
 *
 * alu_adder: ADD, SUB and ADDI with carries and borrows across bits 7, 15, 23 and 31.
 * br_cmp: the six branches at the signed and unsigned boundaries.
 * Each check runs exactly one instruction of its kind, written as inline assembly so that the
 * compiler can neither fold it into a constant nor pick another instruction (a comparison in C
 * may become SLT, which is not br_cmp). It prints one line, its number and ok, or FAIL when the
 * result is wrong:
 *    1 ok
 *   15 FAIL
 * The shadow view shows the values of a failing check.
 * Every check runs; main returns 0 when all hold, or otherwise the number of the first that did
 * not, so the run ends with FAIL exit=<check>.
 *
 * The checks:
 *   1  add   carry out of bit 15 into bit 16
 *   2  add   carry into bit 16 while sum bit 15 is 0
 *   3  add   carry into bit 16 while sum bit 15 is 1
 *   4  add   carry through all 32 bits
 *   5  add   signed overflow, no carry out
 *   6  add   mixed carries
 *   7  sub   0 - 1: borrow through all bits
 *   8  sub   borrow across bit 16
 *   9  sub   x - x = 0 (cin = 1 must carry all the way)
 *  10  sub   signed overflow on subtract
 *  11  addi  ADDI: carry into bit 16
 *  12  addi  ADDI with -1: borrow across bit 16
 *  13  beq   BEQ: only the top bit differs
 *  14  bne   BNE: equal values
 *  15  blt   BLT: -1 < 1 (signed)
 *  16  blt   BLT: 1 < -1 is false
 *  17  blt   BLT: most negative < most positive
 *  18  bge   BGE: 1 >= -1 (signed)
 *  19  bltu  BLTU: 0xFFFFFFFF < 1 is false (unsigned)
 *  20  bltu  BLTU: 0x7FFFFFFF < 0x80000000
 *  21  bgeu  BGEU: 0xFFFFFFFF >= 1 (unsigned)
 *  22  bgeu  BGEU: 0x7FFFFFFF >= 0x80000000 is false
 *
 * Use it with rtl/core/week1_split/alu_adder.sv to see a wrong carry out: that wrapper builds the
 * 32-bit add from two 16-bit adders, the low cout into the high cin. Checks 1 to 4, 7, 8, 11 and
 * 12 carry or borrow across bit 15 into bit 16. Through rtl/core/week1/alu_adder.sv, which leaves cout
 * unconnected, a bug only in cout cannot be seen by any program.
 *
 * A wrong adder also breaks the code around the checks (stack and loop arithmetic, the EXIT
 * address in crt0), so in rtl view it can end in HALT or BUDGET before its check prints. Run in
 * shadow view to stop at the first wrong instruction.
 */
#include "kalam.h"

#define TEXT(a, b, c, d) \
    ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

enum { BR_BEQ, BR_BNE, BR_BLT, BR_BGE, BR_BLTU, BR_BGEU };

static uint32_t check;                  /* the number of the check being reported */
static uint32_t failed;                 /* the first check that did not hold, or 0 */

/* One check's line: its number (two places), then ok, or FAIL if the result is wrong. */
static void __attribute__((noinline)) report(uint32_t got, uint32_t expected)
{
    check++;
    uint32_t units = check;             /* at most 22 checks: two digits, no division */
    uint32_t tens = ' ';
    if (units >= 20u) {
        tens = '2';
        units -= 20u;
    } else if (units >= 10u) {
        tens = '1';
        units -= 10u;
    }
    SIM_PUTC = tens;
    SIM_PUTC = '0' + units;
    uint32_t text = TEXT(' ', 'o', 'k', 0);
    if (got != expected) {
        text = TEXT(' ', 'F', 'A', 'I');
        if (failed == 0u) {
            failed = check;
        }
    }
    for (; text != 0u; text >>= 8) {
        SIM_PUTC = text & 0xffu;
    }
    if (got != expected) {
        SIM_PUTC = 'L';
    }
    SIM_PUTC = '\n';
}

static void __attribute__((noinline)) add_check(uint32_t a, uint32_t b, uint32_t expected)
{
    uint32_t sum;
    __asm__ volatile("add %0, %1, %2" : "=r"(sum) : "r"(a), "r"(b));
    report(sum, expected);
}

static void __attribute__((noinline)) sub_check(uint32_t a, uint32_t b, uint32_t expected)
{
    uint32_t diff;
    __asm__ volatile("sub %0, %1, %2" : "=r"(diff) : "r"(a), "r"(b));
    report(diff, expected);
}

/* ADDI takes its immediate from the instruction, so it must be a constant here. */
#define ADDI_CHECK(a, imm, expected)                                                    \
    do {                                                                                \
        uint32_t sum_;                                                                  \
        __asm__ volatile("addi %0, %1, %2" : "=r"(sum_) : "r"(a), "i"(imm));            \
        report(sum_, (expected));                                                       \
    } while (0)

/* Runs one branch and reports 1 if it was taken, 0 if not. */
static void __attribute__((noinline)) branch_check(uint32_t op, uint32_t a, uint32_t b, uint32_t taken)
{
    uint32_t t = 1u;
    switch (op) {
    case BR_BEQ:  __asm__ volatile("beq  %1, %2, 1f\n li %0, 0\n1:" : "+r"(t) : "r"(a), "r"(b)); break;
    case BR_BNE:  __asm__ volatile("bne  %1, %2, 1f\n li %0, 0\n1:" : "+r"(t) : "r"(a), "r"(b)); break;
    case BR_BLT:  __asm__ volatile("blt  %1, %2, 1f\n li %0, 0\n1:" : "+r"(t) : "r"(a), "r"(b)); break;
    case BR_BGE:  __asm__ volatile("bge  %1, %2, 1f\n li %0, 0\n1:" : "+r"(t) : "r"(a), "r"(b)); break;
    case BR_BLTU: __asm__ volatile("bltu %1, %2, 1f\n li %0, 0\n1:" : "+r"(t) : "r"(a), "r"(b)); break;
    default:      __asm__ volatile("bgeu %1, %2, 1f\n li %0, 0\n1:" : "+r"(t) : "r"(a), "r"(b)); break;
    }
    report(t, taken);
}

int main(void)
{
    add_check(0x0000ffffu, 0x00000001u, 0x00010000u);   /* 1: carry out of bit 15 into bit 16 */
    add_check(0x00007fffu, 0x00008001u, 0x00010000u);   /* 2: carry into bit 16 while sum bit 15 is 0 */
    add_check(0x0000ffffu, 0x0000ffffu, 0x0001fffeu);   /* 3: carry into bit 16 while sum bit 15 is 1 */
    add_check(0xffffffffu, 0x00000001u, 0x00000000u);   /* 4: carry through all 32 bits */
    add_check(0x7fffffffu, 0x00000001u, 0x80000000u);   /* 5: signed overflow, no carry out */
    add_check(0x12345678u, 0x0fedcba8u, 0x22222220u);   /* 6: mixed carries */
    sub_check(0x00000000u, 0x00000001u, 0xffffffffu);   /* 7: 0 - 1: borrow through all bits */
    sub_check(0x00010000u, 0x00000001u, 0x0000ffffu);   /* 8: borrow across bit 16 */
    sub_check(0x00005a5au, 0x00005a5au, 0x00000000u);   /* 9: x - x = 0 (cin = 1 must carry all the way) */
    sub_check(0x80000000u, 0x00000001u, 0x7fffffffu);   /* 10: signed overflow on subtract */
    ADDI_CHECK(0x0000ffffu, 1, 0x00010000u);   /* 11: ADDI: carry into bit 16 */
    ADDI_CHECK(0x00010000u, -1, 0x0000ffffu);   /* 12: ADDI with -1: borrow across bit 16 */
    branch_check(BR_BEQ, 0x80000000u, 0x00000000u, 0u);   /* 13: BEQ: only the top bit differs */
    branch_check(BR_BNE, 0x80000000u, 0x80000000u, 0u);   /* 14: BNE: equal values */
    branch_check(BR_BLT, 0xffffffffu, 0x00000001u, 1u);   /* 15: BLT: -1 < 1 (signed) */
    branch_check(BR_BLT, 0x00000001u, 0xffffffffu, 0u);   /* 16: BLT: 1 < -1 is false */
    branch_check(BR_BLT, 0x80000000u, 0x7fffffffu, 1u);   /* 17: BLT: most negative < most positive */
    branch_check(BR_BGE, 0x00000001u, 0xffffffffu, 1u);   /* 18: BGE: 1 >= -1 (signed) */
    branch_check(BR_BLTU, 0xffffffffu, 0x00000001u, 0u);   /* 19: BLTU: 0xFFFFFFFF < 1 is false (unsigned) */
    branch_check(BR_BLTU, 0x7fffffffu, 0x80000000u, 1u);   /* 20: BLTU: 0x7FFFFFFF < 0x80000000 */
    branch_check(BR_BGEU, 0xffffffffu, 0x00000001u, 1u);   /* 21: BGEU: 0xFFFFFFFF >= 1 (unsigned) */
    branch_check(BR_BGEU, 0x7fffffffu, 0x80000000u, 0u);   /* 22: BGEU: 0x7FFFFFFF >= 0x80000000 is false */
    return (int)failed;
}
