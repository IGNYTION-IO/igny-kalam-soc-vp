// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : blink.c
// Created     : 2026-11-26
// Description : Toggle GPIO0, with a delay timed by the cycle counter.
// =============================================================================
/* blink: toggle GPIO0 BLINKS times, with a delay timed by the cycle counter.
 * Checks: GPIO-01, CNT-01. Spec v1.2.1; SWIG v1.2 section 5.
 * main returns 0, which crt0 writes to EXIT (SIM-01): the run passes when it ends.
 * The counter delay uses unsigned wrap-around, so it is correct across a low-half overflow.
 */
#include "kalam.h"

#define LED                0x01u   /* GPIO0 */
#define BLINKS             4u
#define HALF_PERIOD_CYCLES 1000u   /* short for simulation; 12500000u is 0.5 s at 25 MHz */

static void delay_cycles(uint32_t n)
{
    uint32_t start = CNT_CYCLE_LO;
    while ((uint32_t)(CNT_CYCLE_LO - start) < n) {
    }
}

int main(void)
{
    GPIO_OE = LED;                       /* all pins are inputs after reset */
    for (uint32_t i = 0; i < 2u * BLINKS; i++) {
        GPIO_OUT_TGL = LED;              /* one store; no read-modify-write */
        delay_cycles(HALF_PERIOD_CYCLES);
    }
    return 0;
}
