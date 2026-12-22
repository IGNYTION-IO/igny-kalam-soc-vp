// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : counters.c
// Created     : 2026-11-26
// Description : Read the 64-bit CYCLE and INSTRET counters safely and print them.
// =============================================================================
/* counters: read the 64-bit CYCLE and INSTRET counters safely and print them.
 * Checks: CNT-01, CNT-02, CNT-03. Spec v1.2.1; SWIG v1.2 sections 5 and 8.
 *
 * Each 64-bit read takes _LO first: that read latches the high half, so the _HI read that
 * follows belongs to the same moment (CNT-03, CNT-06).
 * Output through PUTC, one line per counter:  C=<16 hex digits>  I=<16 hex digits>
 * main returns 0 for a pass, or the number of the check that failed.
 */
#include "kalam.h"

static uint64_t read_cycle(void)
{
    uint32_t lo = CNT_CYCLE_LO;          /* latches the high half */
    uint32_t hi = CNT_CYCLE_HI;
    return ((uint64_t)hi << 32) | lo;
}

static uint64_t read_instret(void)
{
    uint32_t lo = CNT_INSTRET_LO;        /* latches the high half */
    uint32_t hi = CNT_INSTRET_HI;
    return ((uint64_t)hi << 32) | lo;
}

static void put_hex32(uint32_t v)
{
    for (int shift = 28; shift >= 0; shift -= 4) {
        uint32_t digit = (v >> shift) & 0xFu;
        SIM_PUTC = (digit < 10u) ? ('0' + digit) : ('a' + digit - 10u);
    }
}

static void put_counter(uint32_t tag, uint64_t value)
{
    SIM_PUTC = tag;
    SIM_PUTC = '=';
    put_hex32((uint32_t)(value >> 32));
    put_hex32((uint32_t)value);
    SIM_PUTC = '\n';
}

int main(void)
{
    uint64_t cycle0 = read_cycle();
    uint64_t instret0 = read_instret();
    uint64_t cycle = read_cycle();
    uint64_t instret = read_instret();
    int fail = 0;

    if (cycle <= cycle0) {
        fail = 1;                        /* CYCLE must advance while the core runs (CNT-01) */
    } else if (instret <= instret0) {
        fail = 2;                        /* INSTRET must advance as instructions retire (CNT-02) */
    } else if (instret > read_cycle()) {
        fail = 3;                        /* never more retired instructions than clocks */
    }

    put_counter('C', cycle);
    put_counter('I', instret);
    return fail;
}
