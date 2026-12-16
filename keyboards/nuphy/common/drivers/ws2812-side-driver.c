// Copyright 2023 Persama (@Persama)
// SPDX-License-Identifier: GPL-2.0-or-later
#include <ch.h>
#include <hal.h>
#include <string.h>

#include "quantum.h"
#include "ws2812-side-driver.h"
#include "ws2812.h"

#ifdef WS2812_TIMING
#    undef WS2812_TIMING
#endif
#ifdef WS2812_T1H
#    undef WS2812_T1H
#endif
#ifdef WS2812_T1L
#    undef WS2812_T1L
#endif
#ifdef WS2812_T0H
#    undef WS2812_T0H
#endif
#ifdef WS2812_T0L
#    undef WS2812_T0L
#endif

#define WS2812_TIMING 850
#define WS2812_T1H 700
#define WS2812_T1L (WS2812_TIMING - WS2812_T1H)
#define WS2812_T0H 150
#define WS2812_T0L (WS2812_TIMING - WS2812_T0H)

/* Adapted from https://github.com/bigjosh/SimpleNeoPixelDemo/ */

#ifndef NOP_FUDGE
#    if defined(STM32F0XX) || defined(STM32F1XX) || defined(GD32VF103) || defined(STM32F3XX) || defined(STM32F4XX) || defined(STM32L0XX) || defined(WB32F3G71xx) || defined(WB32FQ95xx)
#        define NOP_FUDGE 0.4
#    else
#        error ("NOP_FUDGE configuration required")
#        define NOP_FUDGE 1 // this just pleases the compile so the above error is easier to spot
#    endif
#endif

// Push Pull or Open Drain Configuration
// Default Push Pull
#ifndef WS2812_EXTERNAL_PULLUP
#    define WS2812_OUTPUT_MODE PAL_MODE_OUTPUT_PUSHPULL
#else
#    define WS2812_OUTPUT_MODE PAL_MODE_OUTPUT_OPENDRAIN
#endif

// The reset gap can be 6000 ns, but depending on the LED strip it may have to be increased
// to values like 600000 ns. If it is too small, the pixels will show nothing most of the time.
#ifndef WS2812_RES
#    define WS2812_RES (1000 * WS2812_TRST_US) // Width of the low gap between bits to cause a frame to latch
#endif

#define NUMBER_NOPS 6
#define CYCLES_PER_SEC (CPU_CLOCK / NUMBER_NOPS * NOP_FUDGE)
#define NS_PER_SEC (1000000000L) // Note that this has to be SIGNED since we want to be able to check for negative values of derivatives
#define NS_PER_CYCLE (NS_PER_SEC / CYCLES_PER_SEC)
#define NS_TO_CYCLES(n) ((n) / NS_PER_CYCLE)

#define wait_ns(x)                                  \
    do {                                            \
        for (int i = 0; i < NS_TO_CYCLES(x); i++) { \
            __asm__ volatile("nop\n\t"              \
                             "nop\n\t"              \
                             "nop\n\t"              \
                             "nop\n\t"              \
                             "nop\n\t"              \
                             "nop\n\t");            \
        }                                           \
    } while (0)

void side_send_byte(uint8_t byte) {
    // WS2812 protocol wants most significant bits first
    for (unsigned char bit = 0; bit < 8; bit++) {
        bool is_one = byte & (1 << (7 - bit));
        // using something like wait_ns(is_one ? T1L : T0L) here throws off timings
        if (is_one) {
            // 1
            gpio_write_pin_high(DRIVER_SIDE_DI_PIN);
            wait_ns(WS2812_T1H);
            gpio_write_pin_low(DRIVER_SIDE_DI_PIN);
            wait_ns(WS2812_T1L);
        } else {
            // 0
            gpio_write_pin_high(DRIVER_SIDE_DI_PIN);
            wait_ns(WS2812_T0H);
            gpio_write_pin_low(DRIVER_SIDE_DI_PIN);
            wait_ns(WS2812_T0L);
        }
    }
}

// A frame sent right after the LED rail comes up can reach the chain before
// every LED has finished powering up; a LED that misses leading bits shifts the
// colors of the whole chain and keeps them. Unchanged frames are only skipped
// once one has gone out after this window, so the chain always receives a
// frame it was ready for.
#define SIDE_WS2812_SETTLE_MS 100

static rgb_t    last_side_frame[SIDE_LED_NUM];
static bool     side_settling = true;
static uint32_t side_invalidated_at;

void side_ws2812_invalidate(void) {
    side_settling       = true;
    side_invalidated_at = timer_read32();
}

void side_ws2812_setleds(const rgb_t *ledarray) {
    if (!side_settling && memcmp(last_side_frame, ledarray, sizeof(last_side_frame)) == 0) {
        return;
    }

    // this code is very time dependent, so we need to disable interrupts
    chSysLock();

    for (uint8_t i = 0; i < SIDE_LED_NUM; i++) {
        // WS2812 protocol dictates grb order
        side_send_byte(ledarray[i].g);
        side_send_byte(ledarray[i].r);
        side_send_byte(ledarray[i].b);
    }

    //   wait_ns(WS2812_RES);

    chSysUnlock();

    memcpy(last_side_frame, ledarray, sizeof(last_side_frame));
    if (side_settling && timer_elapsed32(side_invalidated_at) >= SIDE_WS2812_SETTLE_MS) {
        side_settling = false;
    }
}
