// Copyright 2017 Jason Williams
// Copyright 2018 Jack Humbert
// Copyright 2018 Yiancar
// Copyright 2026 Ryodeushii
// SPDX-License-Identifier: GPL-2.0-or-later

// IS31FL3733 driver for Halo75 V2, derived from drivers/led/issi/is31fl3733.c.
// Same chip setup and register data; it differs in how frames reach the bus.
//
// The stock driver rewrites all 192 PWM registers of a chip in twelve blocking
// transfers whenever one LED on it changed, which stalls the matrix scan for
// about 7 ms per animated frame. Here frames go out from a driver thread: an
// I2C transfer blocks only the thread that makes it, so the main loop keeps
// scanning. Unchanged 16-byte blocks are skipped, and consecutive changed
// blocks go out as one transfer.
//
// pwm_buffer belongs to the main thread, which draws into it. At flush the
// main thread waits until the previous frame is out, copies the changed blocks
// into sent_buffer and marks them in pending_blocks, then hands both to the
// thread. The thread sends them and hands back. Only one side touches the
// shared state at a time, and every other bus access happens on the main
// thread while the thread is idle, so no lock is needed.

#include <ch.h>
#include <string.h>

#include "common/keyboard.h"
#include "i2c_master.h"
#include "is31fl3733.h"
#include "rgb_matrix.h"
#include "wait.h"

#define PWM_REGISTER_COUNT 192
#define LED_CONTROL_REGISTER_COUNT 24
#define PWM_BLOCK_SIZE 16
#define PWM_BLOCK_COUNT (PWM_REGISTER_COUNT / PWM_BLOCK_SIZE)

#ifndef IS31FL3733_I2C_TIMEOUT
#    define IS31FL3733_I2C_TIMEOUT 100
#endif
// A whole chip (192 bytes) takes about 3 ms on this bus.
#define RUN_TIMEOUT 20

#ifndef IS31FL3733_PWM_FREQUENCY
#    define IS31FL3733_PWM_FREQUENCY IS31FL3733_PWM_FREQUENCY_8K4_HZ
#endif

#ifndef IS31FL3733_GLOBAL_CURRENT
#    define IS31FL3733_GLOBAL_CURRENT 0xFF
#endif

// Stack for i2c_transmit() and the ChibiOS I2C calls; the data goes through
// tx_buffer, not the stack. The earlier Halo75 V2 thread used about 150 bytes
// for the same calls; the rest covers the I2C error path.
#define FLUSH_THREAD_STACK_SIZE 320

_Static_assert(IS31FL3733_DRIVER_COUNT == 2, "i2c_addresses lists two IS31FL3733 chips");

static const uint8_t i2c_addresses[IS31FL3733_DRIVER_COUNT] = {
    IS31FL3733_I2C_ADDRESS_1,
    IS31FL3733_I2C_ADDRESS_2,
};

static uint8_t pwm_buffer[IS31FL3733_DRIVER_COUNT][PWM_REGISTER_COUNT];
static bool    pwm_dirty[IS31FL3733_DRIVER_COUNT];

// What each chip has received, or is receiving. Invalid after init or
// invalidation, when the chip's PWM registers are unknown.
static uint8_t  sent_buffer[IS31FL3733_DRIVER_COUNT][PWM_REGISTER_COUNT];
static bool     sent_valid[IS31FL3733_DRIVER_COUNT];
static uint16_t pending_blocks[IS31FL3733_DRIVER_COUNT];

// Sends of one chip's frame before the thread gives up and leaves the retry to
// the next flush.
#define FRAME_ATTEMPTS 3

// Register address followed by up to one chip of PWM data.
static uint8_t tx_buffer[1 + PWM_REGISTER_COUNT];

// Whether a chip did not acknowledge the last frame. Written by the flush
// thread before it hands back.
static bool last_frame_failed;

static BSEMAPHORE_DECL(frame_ready, true);
static BSEMAPHORE_DECL(frame_done, false);
static THD_WORKING_AREA(flush_thread_area, FLUSH_THREAD_STACK_SIZE);

static void write_register(uint8_t index, uint8_t reg, uint8_t data) {
    i2c_write_register(i2c_addresses[index] << 1, reg, &data, 1, IS31FL3733_I2C_TIMEOUT);
}

static void select_page(uint8_t index, uint8_t page) {
    write_register(index, IS31FL3733_REG_COMMAND_WRITE_LOCK, IS31FL3733_COMMAND_WRITE_LOCK_MAGIC);
    write_register(index, IS31FL3733_REG_COMMAND, page);
}

// Sends the pending blocks of one chip from sent_buffer. The PWM page is
// selected before the first block, as the stock driver does, so a chip left on
// another page cannot take PWM data. Returns whether every write was
// acknowledged.
static bool send_chip(uint8_t index) {
    const uint16_t pending = pending_blocks[index];
    const uint8_t  address = i2c_addresses[index] << 1;
    const uint8_t  unlock  = IS31FL3733_COMMAND_WRITE_LOCK_MAGIC;
    const uint8_t  page    = IS31FL3733_COMMAND_PWM;
    uint8_t        block   = 0;

    bool ok = i2c_write_register(address, IS31FL3733_REG_COMMAND_WRITE_LOCK, &unlock, 1, IS31FL3733_I2C_TIMEOUT) == I2C_STATUS_SUCCESS;
    ok &= i2c_write_register(address, IS31FL3733_REG_COMMAND, &page, 1, IS31FL3733_I2C_TIMEOUT) == I2C_STATUS_SUCCESS;

    while (block < PWM_BLOCK_COUNT) {
        if (!(pending & (1U << block))) {
            block++;
            continue;
        }

        uint8_t first = block;
        do {
            block++;
        } while (block < PWM_BLOCK_COUNT && (pending & (1U << block)));

        const uint8_t reg    = first * PWM_BLOCK_SIZE;
        const uint8_t length = (block - first) * PWM_BLOCK_SIZE;
        tx_buffer[0]         = reg;
        memcpy(&tx_buffer[1], &sent_buffer[index][reg], length);
        ok &= i2c_transmit(address, tx_buffer, length + 1, RUN_TIMEOUT) == I2C_STATUS_SUCCESS;
    }

    return ok;
}

static THD_FUNCTION(flush_thread, arg) {
    (void)arg;

    while (true) {
        chBSemWait(&frame_ready);

        bool failed = false;
        for (uint8_t i = 0; i < IS31FL3733_DRIVER_COUNT; i++) {
            if (pending_blocks[i]) {
                // Retry here first: no further flush may come (a final black
                // frame before suspend, an effect that stopped rendering).
                bool ok = false;
                for (uint8_t attempt = 0; attempt < FRAME_ATTEMPTS && !ok; attempt++) {
                    ok = send_chip(i);
                }
                pending_blocks[i] = 0;
                if (!ok) {
                    // The chip's PWM registers are unknown: send the whole
                    // frame again on the next flush. The main thread reads
                    // these flags only after frame_done, or sets them itself.
                    sent_valid[i] = false;
                    pwm_dirty[i]  = true;
                    failed        = true;
                }
            }
        }
        last_frame_failed = failed;

        chBSemSignal(&frame_done);
    }
}

void nuphy_led_driver_wait_idle(void) {
    chBSemWait(&frame_done);
    chBSemSignal(&frame_done);
}

bool nuphy_led_driver_busy(void) {
    chSysLock();
    const bool busy = chBSemGetStateI(&frame_done);
    chSysUnlock();
    return busy;
}

void nuphy_led_driver_invalidate(void) {
    for (uint8_t i = 0; i < IS31FL3733_DRIVER_COUNT; i++) {
        sent_valid[i] = false;
        pwm_dirty[i]  = true;
    }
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
    // Init runs again on wake. The flush thread must be idle before the main
    // thread uses the bus; it is created once.
    static bool flush_thread_started;
    if (flush_thread_started) {
        nuphy_led_driver_wait_idle();
    }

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
    }
    // The chip PWM registers are now zero; the buffered colors are kept.
    nuphy_led_driver_invalidate();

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

    pwm[led.r]            = red;
    pwm[led.g]            = green;
    pwm[led.b]            = blue;
    pwm_dirty[led.driver] = true;
}

static void set_color_all(uint8_t red, uint8_t green, uint8_t blue) {
    for (int i = 0; i < IS31FL3733_LED_COUNT; i++) {
        set_color(i, red, green, blue);
    }
}

// Copies the changed blocks of one chip into sent_buffer and marks them
// pending. Main thread, with the flush thread idle.
static void queue_changed_blocks(uint8_t index) {
    for (uint8_t block = 0; block < PWM_BLOCK_COUNT; block++) {
        const uint8_t reg  = block * PWM_BLOCK_SIZE;
        uint8_t      *data = &pwm_buffer[index][reg];
        uint8_t      *sent = &sent_buffer[index][reg];

        if (sent_valid[index] && memcmp(data, sent, PWM_BLOCK_SIZE) == 0) {
            continue;
        }
        memcpy(sent, data, PWM_BLOCK_SIZE);
        pending_blocks[index] |= 1U << block;
    }
    sent_valid[index] = true;
}

// Hands the changed blocks to the flush thread and returns without waiting for
// the bus. A frame still being sent is waited for first, so every frame that
// is handed over goes out whole.
static void flush(void) {
    bool dirty = false;
    for (uint8_t i = 0; i < IS31FL3733_DRIVER_COUNT; i++) {
        dirty |= pwm_dirty[i];
    }
    if (!dirty || led_pwr_on_pending()) {
        return;
    }
    // With a chip that stopped answering, every frame runs into its I2C
    // timeouts. Waiting for such a frame would stall the key scan on each
    // flush, so after a failed frame a frame still on the bus is not waited
    // for; the changes stay marked and go out with a later flush.
    if (last_frame_failed && nuphy_led_driver_busy()) {
        return;
    }

    chBSemWait(&frame_done);
    // The thread is idle now, so the flags it sets after a failed frame are
    // final: check every chip again.
    for (uint8_t i = 0; i < IS31FL3733_DRIVER_COUNT; i++) {
        if (pwm_dirty[i]) {
            queue_changed_blocks(i);
            pwm_dirty[i] = false;
        }
    }
    chBSemSignal(&frame_ready);
}

const rgb_matrix_driver_t rgb_matrix_driver = {
    .init          = init_drivers,
    .flush         = flush,
    .set_color     = set_color,
    .set_color_all = set_color_all,
};
