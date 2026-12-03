// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdint.h>

#define PIN(port, pad) (((port) << 4) + (pad))
#define PAL_PORT(pin) ((pin) >> 4)
#define PAL_PAD(pin) ((pin) & 15u)
#define PAL_PORT_BIT(pad) (1u << (pad))

enum { GPIOA, GPIOB, GPIOC, GPIOD };
enum {
    A0 = PIN(GPIOA, 0), A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A15 = PIN(GPIOA, 15),
    B0 = PIN(GPIOB, 0), B1, B3 = PIN(GPIOB, 3), B9 = PIN(GPIOB, 9), B10, B11, B12, B13, B14, B15,
    C0 = PIN(GPIOC, 0), C10 = PIN(GPIOC, 10), C11, C12, C14 = PIN(GPIOC, 14), C15,
    D2 = PIN(GPIOD, 2),
};

enum {
    PAL_STM32_MODE_OUTPUT = 1,
    PAL_STM32_MODE_INPUT = 0,
    PAL_STM32_OTYPE_PUSHPULL = 0,
    PAL_STM32_OSPEED_LOWEST = 0,
    PAL_STM32_OSPEED_HIGHEST = 12,
    PAL_STM32_PUPDR_PULLUP = 16,
    PAL_MODE_OUTPUT_PUSHPULL = PAL_STM32_MODE_OUTPUT,
    PAL_MODE_INPUT_PULLUP = PAL_STM32_MODE_INPUT | PAL_STM32_PUPDR_PULLUP,
};

uint16_t palReadPort(unsigned port);
void palClearPort(unsigned port, unsigned mask);
void palSetPort(unsigned port, unsigned mask);
void palSetGroupMode(unsigned port, unsigned mask, unsigned offset, unsigned mode);
