// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : toggle.c
// Created     : 2026-12-11
// Description : A light that runs across the eight GPIO LEDs and back, moved with OUT_TGL.
// =============================================================================
/* toggle: a light runs from GPIO0 to GPIO7 and back, then every LED flips twice.
 * Checks: GPIO-01, CNT-01. Spec v1.2.1; SWIG v1.2 section 5.
 *
 * All eight pins are outputs. Each step is one store to a set, clear or toggle register, so no
 * step reads OUT back:
 *   OUT_SET = 0x01            GPIO0 lights
 *   OUT_TGL = 0x03 << i       the light moves from GPIO i to GPIO i+1 (i = 0..6), then back
 *   OUT_TGL = 0xff, twice     every LED flips, and flips back
 *   OUT_CLR = 0x01            all LEDs off
 * One round is 18 steps; the program runs ROUNDS rounds and returns 0, which crt0 writes to EXIT.
 * One round of 50 000-cycle steps is 900 000 cycles, inside the runner's default budget of
 * 1 000 000; more rounds need a larger --max-cycles, except with --interactive.
 *
 * STEP_CYCLES is the delay between steps, timed by the cycle counter. 50 000 cycles is 2 ms on
 * the 25 MHz chip; the virtual prototype runs far slower than the chip, so a step is easy to see
 * there. Both numbers can be changed at build time:
 *   make -C fw DEMOS=toggle EXTRA_CFLAGS="-DSTEP_CYCLES=1000 -DROUNDS=3"
 */
#include "kalam.h"

#ifndef STEP_CYCLES
#define STEP_CYCLES 50000u
#endif
#ifndef ROUNDS
#define ROUNDS 1u
#endif

#define ALL_LEDS 0xffu

static void wait_step(void)
{
    uint32_t start = CNT_CYCLE_LO;
    while ((uint32_t)(CNT_CYCLE_LO - start) < (uint32_t)(STEP_CYCLES)) {
    }
}

int main(void)
{
    GPIO_OE = ALL_LEDS;                          /* all pins are inputs after reset */
    for (uint32_t round = 0; round < (uint32_t)(ROUNDS); round++) {
        GPIO_OUT_SET = 0x01u;                    /* GPIO0 on */
        wait_step();
        for (uint32_t i = 0; i < 7u; i++) {      /* up: GPIO1 .. GPIO7 */
            GPIO_OUT_TGL = 0x03u << i;
            wait_step();
        }
        for (uint32_t i = 7u; i-- > 0;) {        /* down: GPIO6 .. GPIO0 */
            GPIO_OUT_TGL = 0x03u << i;
            wait_step();
        }
        GPIO_OUT_TGL = ALL_LEDS;                 /* every LED but GPIO0 on */
        wait_step();
        GPIO_OUT_TGL = ALL_LEDS;                 /* only GPIO0 on again */
        wait_step();
        GPIO_OUT_CLR = 0x01u;                    /* all off */
        wait_step();
    }
    return 0;
}
