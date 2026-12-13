// Copyright 2026 Ryodeushii
// SPDX-License-Identifier: GPL-2.0-or-later

// RGB matrix driver for a WS2812 chain on a timer PWM channel fed by circular
// DMA (STM32F0, 16-bit timer). Same signal as QMK's ws2812_pwm driver; flush
// only re-encodes LEDs whose color changed, and encodes a byte with two table
// lookups and two word stores instead of eight bit tests.

#include <ch.h>
#include <hal.h>
#include <string.h>

#include "chibios_config.h"
#include "gpio.h"
#include "rgb_matrix.h"
#include "rgb_matrix_drivers.h"
#include "ws2812.h"

#define LED_COUNT RGB_MATRIX_LED_COUNT
_Static_assert(LED_COUNT <= 255, "LED indices are uint8_t");

#define PWM_FREQUENCY (1000000000 / WS2812_TIMING)
#define PWM_TICK_FREQUENCY (CPU_CLOCK / 2)
#define PWM_PERIOD (PWM_TICK_FREQUENCY / PWM_FREQUENCY)
#define DUTYCYCLE_0 (PWM_TICK_FREQUENCY / (1000000000 / WS2812_T0H))
#define DUTYCYCLE_1 (PWM_TICK_FREQUENCY / (1000000000 / WS2812_T1H))
_Static_assert(DUTYCYCLE_1 <= 255, "a 1 bit must fit the byte-wide DMA buffer");

#define COLOR_BITS 24
#define RESET_BIT_N (1000 * WS2812_TRST_US / WS2812_TIMING)
#define COLOR_BIT_N (LED_COUNT * COLOR_BITS)
#define BIT_N (COLOR_BIT_N + RESET_BIT_N)

#define OUTPUT_MODE (PAL_MODE_ALTERNATE(WS2812_PWM_PAL_MODE) | PAL_OUTPUT_TYPE_PUSHPULL | PAL_OUTPUT_SPEED_HIGHEST | PAL_PUPDR_FLOATING)

// One duty-cycle byte per bit, most significant bit first, then a low reset
// gap. Word-aligned so each color byte (8 duty bytes at an offset that is a
// multiple of 8) is written as two words.
static uint8_t frame_buffer[BIT_N + 1] __attribute__((aligned(4)));

typedef struct {
    uint8_t r, g, b;
} color_t;

static color_t leds[LED_COUNT];
static color_t encoded[LED_COUNT]; // what frame_buffer currently holds

#define D(bit) ((uint32_t)((bit) ? DUTYCYCLE_1 : DUTYCYCLE_0))
#define NIBBLE(n) (D((n) & 8) | D((n) & 4) << 8 | D((n) & 2) << 16 | D((n) & 1) << 24)

// Duty bytes for a nibble, first bit in the lowest byte (little-endian store).
static const uint32_t nibble_duty[16] = {
    NIBBLE(0), NIBBLE(1), NIBBLE(2),  NIBBLE(3),  NIBBLE(4),  NIBBLE(5),  NIBBLE(6),  NIBBLE(7),
    NIBBLE(8), NIBBLE(9), NIBBLE(10), NIBBLE(11), NIBBLE(12), NIBBLE(13), NIBBLE(14), NIBBLE(15),
};

static inline void encode_byte(uint32_t *out, uint8_t value) {
    out[0] = nibble_duty[value >> 4];
    out[1] = nibble_duty[value & 0x0F];
}

static void encode_led(uint8_t index, color_t c) {
    uint32_t *out = (uint32_t *)&frame_buffer[index * COLOR_BITS];

    // WS2812 byte order: green, red, blue.
    encode_byte(&out[0], c.g);
    encode_byte(&out[2], c.r);
    encode_byte(&out[4], c.b);
}

static void ws2812_matrix_init(void) {
    memset(frame_buffer, DUTYCYCLE_0, COLOR_BIT_N);
    memset(&frame_buffer[COLOR_BIT_N], 0, RESET_BIT_N + 1);
    memset(encoded, 0, sizeof(encoded)); // the buffer now holds all-black

    palSetLineMode(WS2812_DI_PIN, OUTPUT_MODE);

    static const PWMConfig pwm_config = {
        .frequency = PWM_TICK_FREQUENCY,
        .period    = PWM_PERIOD,
        .callback  = NULL,
        .channels =
            {
                [0 ... 3]                = {.mode = PWM_OUTPUT_DISABLED, .callback = NULL},
                [WS2812_PWM_CHANNEL - 1] = {.mode = PWM_OUTPUT_ACTIVE_HIGH, .callback = NULL},
            },
        .cr2  = 0,
        .dier = TIM_DIER_UDE, // DMA loads the next duty cycle on each update event
    };

    dmaStreamAlloc(WS2812_PWM_DMA_STREAM - STM32_DMA_STREAM(0), 10, NULL, NULL);
    dmaStreamSetPeripheral(WS2812_PWM_DMA_STREAM, &(WS2812_PWM_DRIVER.tim->CCR[WS2812_PWM_CHANNEL - 1]));
    dmaStreamSetMemory0(WS2812_PWM_DMA_STREAM, frame_buffer);
    dmaStreamSetMode(WS2812_PWM_DMA_STREAM, STM32_DMA_CR_CHSEL(WS2812_PWM_DMA_CHANNEL) | STM32_DMA_CR_DIR_M2P | STM32_DMA_CR_PSIZE_HWORD | STM32_DMA_CR_MSIZE_BYTE | STM32_DMA_CR_MINC | STM32_DMA_CR_CIRC | STM32_DMA_CR_PL(3));
    dmaStreamSetTransactionSize(WS2812_PWM_DMA_STREAM, BIT_N);
    dmaStreamEnable(WS2812_PWM_DMA_STREAM);

    pwmStart(&WS2812_PWM_DRIVER, &pwm_config);
    pwmEnableChannel(&WS2812_PWM_DRIVER, WS2812_PWM_CHANNEL - 1, 0);
}

static void ws2812_matrix_set_color(int index, uint8_t r, uint8_t g, uint8_t b) {
    leds[index] = (color_t){r, g, b};
}

static void ws2812_matrix_set_color_all(uint8_t r, uint8_t g, uint8_t b) {
    for (uint8_t i = 0; i < LED_COUNT; i++) {
        leds[i] = (color_t){r, g, b};
    }
}

static void ws2812_matrix_flush(void) {
    for (uint8_t i = 0; i < LED_COUNT; i++) {
        color_t c = leds[i];
        if (c.r == encoded[i].r && c.g == encoded[i].g && c.b == encoded[i].b) {
            continue;
        }
        encode_led(i, c);
        encoded[i] = c;
    }
}

const rgb_matrix_driver_t rgb_matrix_driver = {
    .init          = ws2812_matrix_init,
    .flush         = ws2812_matrix_flush,
    .set_color     = ws2812_matrix_set_color,
    .set_color_all = ws2812_matrix_set_color_all,
};
