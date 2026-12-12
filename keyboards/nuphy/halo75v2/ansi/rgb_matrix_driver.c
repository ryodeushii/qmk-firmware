// Copyright 2017 Jason Williams
// Copyright 2018 Jack Humbert
// Copyright 2018 Yiancar
// Copyright 2026 Ryodeushii
// SPDX-License-Identifier: GPL-2.0-or-later

// IS31FL3733 driver for Halo75 V2, derived from drivers/led/issi/is31fl3733.c.
//
// The stock driver rewrites all 192 PWM registers of a chip in one blocking
// burst whenever one LED on it changed. The halo LEDs are animated on most
// frames, so that burst stalls the matrix scan for milliseconds. This driver
// sends the same register data, but only the 16-byte blocks that changed, and
// spreads a rendered frame over several main loop passes.

#include "rgb_matrix_driver.h"

#include <string.h>

#include "i2c_master.h"
#include "is31fl3733.h"
#include "common/keyboard.h"
#include "rgb_matrix.h"
#include "wait.h"

#define PWM_REGISTER_COUNT 192
#define LED_CONTROL_REGISTER_COUNT 24
#define PWM_BLOCK_SIZE 16
#define PWM_BLOCK_COUNT (PWM_REGISTER_COUNT / PWM_BLOCK_SIZE)
#define ALL_PWM_BLOCKS ((1U << PWM_BLOCK_COUNT) - 1)

#ifndef IS31FL3733_I2C_TIMEOUT
#    define IS31FL3733_I2C_TIMEOUT 100
#endif

#ifndef IS31FL3733_PWM_FREQUENCY
#    define IS31FL3733_PWM_FREQUENCY IS31FL3733_PWM_FREQUENCY_8K4_HZ
#endif

#ifndef IS31FL3733_GLOBAL_CURRENT
#    define IS31FL3733_GLOBAL_CURRENT 0xFF
#endif

// I2C transfers allowed per main loop pass while a deferred frame drains.
// A page select counts as one. Two transfers block for about 0.4 ms at 1 MHz.
#ifndef HALO75_RGB_FLUSH_TRANSFERS_PER_PASS
#    define HALO75_RGB_FLUSH_TRANSFERS_PER_PASS 2
#endif

_Static_assert(IS31FL3733_DRIVER_COUNT == 2, "Halo75 V2 has two IS31FL3733 chips");

static const uint8_t i2c_addresses[IS31FL3733_DRIVER_COUNT] = {
    IS31FL3733_I2C_ADDRESS_1,
    IS31FL3733_I2C_ADDRESS_2,
};

static uint8_t pwm_buffer[IS31FL3733_DRIVER_COUNT][PWM_REGISTER_COUNT];

// One bit per 16-byte PWM block.
// dirty: changed since the last flush. pending: flushed, not yet on the bus.
static uint16_t dirty_blocks[IS31FL3733_DRIVER_COUNT];
static uint16_t pending_blocks[IS31FL3733_DRIVER_COUNT];
// The PWM page is selected again before the first block of every flush, as the
// stock driver does, so a chip left on another page cannot take PWM data.
static bool page_pending[IS31FL3733_DRIVER_COUNT];
static bool defer_next_flush;

static void write_register(uint8_t index, uint8_t reg, uint8_t data) {
    i2c_write_register(i2c_addresses[index] << 1, reg, &data, 1, IS31FL3733_I2C_TIMEOUT);
}

static void select_page(uint8_t index, uint8_t page) {
    write_register(index, IS31FL3733_REG_COMMAND_WRITE_LOCK, IS31FL3733_COMMAND_WRITE_LOCK_MAGIC);
    write_register(index, IS31FL3733_REG_COMMAND, page);
}

static void init_chip(uint8_t index, const uint8_t *led_control) {
    // Shutdown is disabled last so the LEDs are never driven with stale data.
    select_page(index, IS31FL3733_COMMAND_LED_CONTROL);
    for (uint8_t i = 0; i < LED_CONTROL_REGISTER_COUNT; i++) {
        write_register(index, i, 0x00);
    }

    select_page(index, IS31FL3733_COMMAND_PWM);
    for (uint8_t i = 0; i < PWM_REGISTER_COUNT; i++) {
        write_register(index, i, 0x00);
    }

    select_page(index, IS31FL3733_COMMAND_FUNCTION);
    write_register(index, IS31FL3733_FUNCTION_REG_SW_PULLUP, IS31FL3733_SW_PULLUP);
    write_register(index, IS31FL3733_FUNCTION_REG_CS_PULLDOWN, IS31FL3733_CS_PULLDOWN);
    write_register(index, IS31FL3733_FUNCTION_REG_GLOBAL_CURRENT, IS31FL3733_GLOBAL_CURRENT);
    write_register(index, IS31FL3733_FUNCTION_REG_CONFIGURATION, ((IS31FL3733_SYNC_NONE & 0b11) << 6) | ((IS31FL3733_PWM_FREQUENCY & 0b111) << 3) | 0x01);

    // Wait 10ms to ensure the device has woken up.
    wait_ms(10);

    select_page(index, IS31FL3733_COMMAND_LED_CONTROL);
    for (uint8_t i = 0; i < LED_CONTROL_REGISTER_COUNT; i++) {
        write_register(index, i, led_control[i]);
    }
}

static void init_drivers(void) {
    uint8_t led_control[IS31FL3733_DRIVER_COUNT][LED_CONTROL_REGISTER_COUNT] = {0};

    for (uint8_t i = 0; i < IS31FL3733_LED_COUNT; i++) {
        is31fl3733_led_t led;
        memcpy_P(&led, &g_is31fl3733_leds[i], sizeof(led));

        led_control[led.driver][led.r / 8] |= 1 << (led.r % 8);
        led_control[led.driver][led.g / 8] |= 1 << (led.g % 8);
        led_control[led.driver][led.b / 8] |= 1 << (led.b % 8);
    }

    i2c_init();

    for (uint8_t i = 0; i < IS31FL3733_DRIVER_COUNT; i++) {
        init_chip(i, led_control[i]);

        // The chip PWM registers are now zero; the buffered colors are kept.
        dirty_blocks[i]   = ALL_PWM_BLOCKS;
        pending_blocks[i] = 0;
        page_pending[i]   = false;
    }
    defer_next_flush = false;
}

static void set_color(int index, uint8_t red, uint8_t green, uint8_t blue) {
    if (index < 0 || index >= IS31FL3733_LED_COUNT) {
        return;
    }

    is31fl3733_led_t led;
    memcpy_P(&led, &g_is31fl3733_leds[index], sizeof(led));

    uint8_t *pwm = pwm_buffer[led.driver];
    if (pwm[led.r] == red && pwm[led.g] == green && pwm[led.b] == blue) {
        return;
    }

    pwm[led.r] = red;
    pwm[led.g] = green;
    pwm[led.b] = blue;
    dirty_blocks[led.driver] |= (1U << (led.r / PWM_BLOCK_SIZE)) | (1U << (led.g / PWM_BLOCK_SIZE)) | (1U << (led.b / PWM_BLOCK_SIZE));
}

static void set_color_all(uint8_t red, uint8_t green, uint8_t blue) {
    for (int i = 0; i < IS31FL3733_LED_COUNT; i++) {
        set_color(i, red, green, blue);
    }
}

// Move changed blocks to the send queue. Blocks still queued from an earlier
// frame stay queued and will carry the newest data.
static void queue_dirty_blocks(void) {
    for (uint8_t i = 0; i < IS31FL3733_DRIVER_COUNT; i++) {
        if (dirty_blocks[i]) {
            pending_blocks[i] |= dirty_blocks[i];
            dirty_blocks[i] = 0;
            page_pending[i] = true;
        }
    }
}

// Send up to `budget` transfers of the queue. Returns the unused budget.
static uint8_t send_pending(uint8_t budget) {
    for (uint8_t i = 0; i < IS31FL3733_DRIVER_COUNT && budget; i++) {
        if (!pending_blocks[i]) {
            continue;
        }

        if (page_pending[i]) {
            select_page(i, IS31FL3733_COMMAND_PWM);
            page_pending[i] = false;
            budget--;
        }

        while (pending_blocks[i] && budget) {
            const uint8_t block = __builtin_ctz(pending_blocks[i]);
            const uint8_t reg   = block * PWM_BLOCK_SIZE;

            pending_blocks[i] &= ~(1U << block);
            i2c_write_register(i2c_addresses[i] << 1, reg, &pwm_buffer[i][reg], PWM_BLOCK_SIZE, IS31FL3733_I2C_TIMEOUT);
            budget--;
        }
    }
    return budget;
}

void halo75_rgb_defer_next_flush(void) {
    defer_next_flush = true;
}

void halo75_rgb_flush_task(void) {
    send_pending(HALO75_RGB_FLUSH_TRANSFERS_PER_PASS);
}

void nuphy_rgb_flush_now(void) {
    defer_next_flush = false;
    queue_dirty_blocks();
    send_pending(UINT8_MAX);
}

static void flush(void) {
    if (defer_next_flush) {
        defer_next_flush = false;
        queue_dirty_blocks();
        return;
    }
    nuphy_rgb_flush_now();
}

const rgb_matrix_driver_t rgb_matrix_driver = {
    .init          = init_drivers,
    .flush         = flush,
    .set_color     = set_color,
    .set_color_all = set_color_all,
};
