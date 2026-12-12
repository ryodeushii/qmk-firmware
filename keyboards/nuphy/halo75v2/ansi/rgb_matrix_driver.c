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
// sends a rendered frame from its own thread: an I2C transfer blocks only the
// thread that makes it, so the main loop keeps scanning while the bytes go out.

#include "rgb_matrix_driver.h"

#include <ch.h>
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

// Stack of the flush thread, on top of the RTOS's own per-thread overhead.
// Normal sends were measured to leave 112 bytes of a 256-byte stack unused;
// the extra covers the I2C error path, which that measurement did not reach.
#define FLUSH_THREAD_STACK_SIZE 384

_Static_assert(IS31FL3733_DRIVER_COUNT == 2, "Halo75 V2 has two IS31FL3733 chips");

static const uint8_t i2c_addresses[IS31FL3733_DRIVER_COUNT] = {
    IS31FL3733_I2C_ADDRESS_1,
    IS31FL3733_I2C_ADDRESS_2,
};

// pwm_buffer is what the main thread draws into. The lighting code repaints
// LEDs and then draws indicators over them, so between flushes it can hold a
// state that must never reach the LEDs. queued_buffer holds the blocks as they
// were at the last flush, and is the only data that goes on the bus.
static uint8_t pwm_buffer[IS31FL3733_DRIVER_COUNT][PWM_REGISTER_COUNT];
static uint8_t queued_buffer[IS31FL3733_DRIVER_COUNT][PWM_REGISTER_COUNT];

// One bit per 16-byte PWM block.
// dirty: changed since the last flush. pending: flushed, not yet on the bus.
// The main thread owns pwm_buffer and dirty_blocks. The send queue
// (queued_buffer, pending_blocks, page_pending) is shared with the flush
// thread and only written inside a system lock.
static uint16_t dirty_blocks[IS31FL3733_DRIVER_COUNT];
static uint16_t pending_blocks[IS31FL3733_DRIVER_COUNT];
// The PWM page is selected again before the first block of every flush, as the
// stock driver does, so a chip left on another page cannot take PWM data.
static bool page_pending[IS31FL3733_DRIVER_COUNT];
static bool defer_next_flush;

// Held for every transfer and for a whole chip init, so the main thread and the
// flush thread never interleave on the bus. Whoever holds it knows that no
// other transfer is in flight.
static MUTEX_DECL(bus_mutex);
static BSEMAPHORE_DECL(queue_signal, true);
static THD_WORKING_AREA(flush_thread_area, FLUSH_THREAD_STACK_SIZE);
static THD_FUNCTION(flush_thread, arg);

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

    chMtxLock(&bus_mutex);
    for (uint8_t i = 0; i < IS31FL3733_DRIVER_COUNT; i++) {
        init_chip(i, led_control[i]);

        // The chip PWM registers are now zero; the buffered colors are kept.
        dirty_blocks[i] = ALL_PWM_BLOCKS;
        chSysLock();
        pending_blocks[i] = 0;
        page_pending[i]   = false;
        chSysUnlock();
    }
    chMtxUnlock(&bus_mutex);
    defer_next_flush = false;

    // init runs again on wake; the thread is created once.
    static bool flush_thread_started;
    if (!flush_thread_started) {
        flush_thread_started = true;
        // Above the main thread, which never sleeps: the flush thread must run
        // as soon as a transfer completes, and it gives the CPU back while the
        // next one is on the bus.
        chThdCreateStatic(flush_thread_area, sizeof(flush_thread_area), NORMALPRIO + 1, flush_thread, NULL);
    }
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

// Copy changed blocks to the send queue. A block still queued from an earlier
// frame is overwritten and goes out once, with the newest data. Each block is
// copied and queued in one short system lock, so the flush thread never sees
// part of one.
static void queue_dirty_blocks(void) {
    for (uint8_t i = 0; i < IS31FL3733_DRIVER_COUNT; i++) {
        uint16_t dirty = dirty_blocks[i];

        dirty_blocks[i] = 0;
        while (dirty) {
            const uint8_t block = __builtin_ctz(dirty);
            const uint8_t reg   = block * PWM_BLOCK_SIZE;

            dirty &= ~(1U << block);
            chSysLock();
            memcpy(&queued_buffer[i][reg], &pwm_buffer[i][reg], PWM_BLOCK_SIZE);
            pending_blocks[i] |= 1U << block;
            page_pending[i] = true;
            chSysUnlock();
        }
    }
}

// Take one transfer off the queue and send it: a page select or one PWM block.
// Returns false when the queue was empty; at that point nothing is in flight
// either, because the bus mutex was free.
//
// The block is copied out of queued_buffer in the same lock that takes it off
// the queue, so a newer frame queued during the transfer cannot change it.
static bool send_next(void) {
    bool sent = false;

    chMtxLock(&bus_mutex);
    for (uint8_t i = 0; i < IS31FL3733_DRIVER_COUNT && !sent; i++) {
        uint8_t block = 0;
        uint8_t data[PWM_BLOCK_SIZE];

        chSysLock();
        const uint16_t pending = pending_blocks[i];
        const bool     page    = pending && page_pending[i];
        if (page) {
            page_pending[i] = false;
        } else if (pending) {
            block             = __builtin_ctz(pending);
            pending_blocks[i] = pending & ~(1U << block);
            memcpy(data, &queued_buffer[i][block * PWM_BLOCK_SIZE], PWM_BLOCK_SIZE);
        }
        chSysUnlock();

        if (!pending) {
            continue;
        }
        if (page) {
            select_page(i, IS31FL3733_COMMAND_PWM);
        } else {
            const uint8_t reg = block * PWM_BLOCK_SIZE;
            i2c_write_register(i2c_addresses[i] << 1, reg, data, PWM_BLOCK_SIZE, IS31FL3733_I2C_TIMEOUT);
        }
        sent = true;
    }
    chMtxUnlock(&bus_mutex);

    return sent;
}

static THD_FUNCTION(flush_thread, arg) {
    (void)arg;

    while (true) {
        chBSemWait(&queue_signal);
        while (send_next()) {
        }
    }
}

void halo75_rgb_defer_next_flush(void) {
    defer_next_flush = true;
}

void nuphy_rgb_flush_now(void) {
    defer_next_flush = false;
    queue_dirty_blocks();
    while (send_next()) {
    }
}

static void flush(void) {
    if (defer_next_flush) {
        defer_next_flush = false;
        queue_dirty_blocks();
        chBSemSignal(&queue_signal);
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
