// =============================================================================
// Ignytion IO — DKSF-VP
// Copyright (c) 2026 Ignytion IO. All rights reserved.
// Author      : Soumyajeet Mandal <soumyajeet.mandal@ignytion.io>
// File        : button_counter.c
// Created     : 2026-12-11
// Description : Count button presses on GPIO6 (up) and GPIO7 (down); show the count on GPIO0-4.
// =============================================================================
/* button_counter: three buttons and five LEDs.
 * Checks: GPIO-01, GPIO-02, SIM-01. Spec v1.2.1; SWIG v1.2 sections 5 and 8.
 *
 *   GPIO6  button "up":    the count goes up by one
 *   GPIO7  button "down":  the count goes down by one
 *   GPIO5  button "done":  the program ends; main returns 0, which crt0 writes to EXIT
 *   GPIO0 to GPIO4         five LEDs show the count in binary
 *
 * Each change of the count is printed as one line, count=<n>. Five LEDs hold 0 to 31, so the
 * count wraps: one up from 31 gives 0, and one down from 0 gives 31.
 *
 * Kalam's GPIO has no edge latch: IN only shows whether each pin is high now. The program finds a
 * press itself, by reading IN over and over and keeping the bits that are 1 now but were 0 at the
 * read before (a rising edge). A press is seen only if it is still held at the next read, so the
 * loop reads IN often: every pass is a few dozen instructions, far fewer than the 5 000 cycles a
 * press must at least last. Buttons on the virtual board are clean; a real button bounces, and
 * would need a debounce delay as well.
 */
#include "kalam.h"

#define LEDS 0x1fu      /* GPIO0 to GPIO4: the count */
#define DONE 0x20u      /* GPIO5 */
#define UP   0x40u      /* GPIO6 */
#define DOWN 0x80u      /* GPIO7 */

static void show(uint32_t count)
{
    GPIO_OUT = count;                    /* the LEDs */
    SIM_PUTC = 'c';
    SIM_PUTC = 'o';
    SIM_PUTC = 'u';
    SIM_PUTC = 'n';
    SIM_PUTC = 't';
    SIM_PUTC = '=';
    uint32_t tens = 0;                   /* no divide instruction in RV32I: count the tens */
    while (count >= 10u) {
        count -= 10u;
        tens++;
    }
    if (tens != 0u) {
        SIM_PUTC = '0' + tens;
    }
    SIM_PUTC = '0' + count;
    SIM_PUTC = '\n';
}

int main(void)
{
    uint32_t count = 0;
    GPIO_OE = LEDS;                      /* GPIO5, GPIO6 and GPIO7 stay inputs */
    uint32_t before = 0;                 /* as at reset: no button pressed, so a button already
                                            held at the first read counts as one press */
    for (;;) {
        uint32_t now = GPIO_IN;
        uint32_t pressed = now & ~before;    /* rising edges since the last read */
        before = now;
        if (pressed & UP) {
            count = (count + 1u) & LEDS;
            show(count);
        }
        if (pressed & DOWN) {
            count = (count - 1u) & LEDS;
            show(count);
        }
        if (pressed & DONE) {
            return 0;
        }
    }
}
