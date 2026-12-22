// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : registers.c
// Created     : 2026-12-11
// Description : A self-checking tour of the GPIO and counter registers and of data memory.
// =============================================================================
/* registers: a self-checking tour of the GPIO and counter registers and of data memory.
 * Checks: section 3 access rules, section 7 GPIO and counter registers, GPIO-01, CNT-01, CNT-02,
 * MEM-03, MEM-04. Spec v1.2.1; SWIG v1.2 sections 5 and 8.
 *
 * Each step does one access, or a few, and prints one line: its number, what it did, and the
 * value read back in hex where there is one. For example
 *   5 TGL ff OUT f3     a write of 0xff to OUT_TGL flips every OUT bit: 0x0c becomes 0xf3
 *   6 WO reads 00       OUT_SET, OUT_CLR and OUT_TGL are write-only: a read gives 0
 *   7 IN read-only 00   a write to IN is ignored: IN reads what it read before
 * A step that does not hold adds FAIL to its line. Every step runs; main returns 0 when every
 * step holds, or otherwise the number of the first step that did not, so the run ends with
 * FAIL exit=<step>.
 *
 * Text cannot be kept in data memory on Kalam-SoC: the core cannot load from instruction memory,
 * and the link refuses constant data. The text is therefore built in code: TEXT packs up to four
 * characters into one 32-bit word, the first character in the low byte, and say() prints them.
 */
#include "kalam.h"

#define TEXT(a, b, c, d) \
    ((uint32_t)(a) | (uint32_t)(b) << 8 | (uint32_t)(c) << 16 | (uint32_t)(d) << 24)

/* A step that checks a rule, not a value read, passes RULE as the expected value, and RULE as the
 * value got when the rule held. */
#define RULE 0xffffffffu

static uint32_t step;                   /* the number of the step being checked */
static uint32_t failed;                 /* the first step that did not hold, or 0 */
static volatile uint32_t word;          /* one word of data memory, unwritten until step 11 */

static void say(uint32_t text)
{
    while (text != 0u) {
        SIM_PUTC = text & 0xffu;
        text >>= 8;
    }
}

/* One step's line: its number, up to twelve characters of text, then the value read in hex: two
 * digits, or eight for a value wider than a byte, and none for a rule. */
static void report(uint32_t text1, uint32_t text2, uint32_t text3, uint32_t got, uint32_t expected)
{
    step++;
    uint32_t units = step;
    if (units >= 10u) {
        SIM_PUTC = '1';
        units -= 10u;
    }
    SIM_PUTC = '0' + units;
    SIM_PUTC = ' ';
    say(text1);
    say(text2);
    say(text3);
    if (expected != RULE) {
        SIM_PUTC = ' ';
        for (uint32_t shift = expected > 0xffu ? 32u : 8u; shift != 0u;) {
            shift -= 4u;
            uint32_t digit = (got >> shift) & 0xfu;
            SIM_PUTC = digit < 10u ? '0' + digit : 'a' - 10u + digit;
        }
    }
    if (got != expected) {
        say(TEXT(' ', 'F', 'A', 'I'));
        say('L');
        if (failed == 0u) {
            failed = step;
        }
    }
    SIM_PUTC = '\n';
}

int main(void)
{
    /* GPIO: OE and OUT are read-write. */
    GPIO_OE = 0x0fu;
    report(TEXT('O', 'E', 0, 0), 0, 0, GPIO_OE, 0x0fu);
    GPIO_OUT = 0x05u;
    report(TEXT('O', 'U', 'T', 0), 0, 0, GPIO_OUT, 0x05u);

    /* OUT_SET, OUT_CLR and OUT_TGL change only the OUT bits written as 1. */
    GPIO_OUT_SET = 0x0au;
    report(TEXT('S', 'E', 'T', ' '), TEXT('0', 'a', ' ', 'O'), TEXT('U', 'T', 0, 0), GPIO_OUT, 0x0fu);
    GPIO_OUT_CLR = 0x03u;
    report(TEXT('C', 'L', 'R', ' '), TEXT('0', '3', ' ', 'O'), TEXT('U', 'T', 0, 0), GPIO_OUT, 0x0cu);
    GPIO_OUT_TGL = 0xffu;
    report(TEXT('T', 'G', 'L', ' '), TEXT('f', 'f', ' ', 'O'), TEXT('U', 'T', 0, 0), GPIO_OUT, 0xf3u);

    /* Access rules (section 3): a write-only register reads 0; a write to IN is ignored. */
    report(TEXT('W', 'O', ' ', 'r'), TEXT('e', 'a', 'd', 's'), 0,
           GPIO_OUT_SET | GPIO_OUT_CLR | GPIO_OUT_TGL, 0x00u);
    uint32_t in = GPIO_IN;
    GPIO_IN = ~in;
    report(TEXT('I', 'N', ' ', 'r'), TEXT('e', 'a', 'd', '-'), TEXT('o', 'n', 'l', 'y'), GPIO_IN, in);

    /* The counters count up (CNT-01, CNT-02), never more instructions than cycles, and a write
     * to them is ignored: they are read-only. */
    uint32_t cycle = CNT_CYCLE_LO;
    uint32_t instret = CNT_INSTRET_LO;
    report(TEXT('c', 'o', 'u', 'n'), TEXT('t', 'e', 'r', 's'), TEXT(' ', 'u', 'p', 0),
           CNT_CYCLE_LO > cycle && CNT_INSTRET_LO > instret && CNT_INSTRET_LO <= CNT_CYCLE_LO ? RULE : 0u,
           RULE);
    cycle = CNT_CYCLE_LO;
    CNT_CYCLE_LO = 0u;
    report(TEXT('C', 'Y', 'C', 'L'), TEXT('E', ' ', 'r', 'o'), 0,
           CNT_CYCLE_LO > cycle ? RULE : 0u, RULE);

    /* Data memory starts at zero (MEM-04), and a byte store changes one byte only: the low byte
     * of a word is at its lowest address (little-endian). */
    report(TEXT('D', 'M', 'E', 'M'), TEXT(' ', 'r', 'e', 's'), TEXT('e', 't', 0, 0), word, 0x00u);
    word = 0x11223344u;
    ((volatile uint8_t *)&word)[1] = 0xaau;
    report(TEXT('D', 'M', 'E', 'M'), TEXT(' ', 's', 'b', 0), 0, word, 0x1122aa44u);
    return failed;
}
