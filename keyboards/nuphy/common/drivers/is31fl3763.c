/* Copyright 2017 Jason Williams
 * Copyright 2018 Jack Humbert
 * Copyright 2018 Yiancar
 * Copyright 2021 Doni Crosby
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "is31fl3763.h"

#include <ch.h>
#include <string.h>

#include "common/keyboard.h"
#include "i2c_master.h"
#include "rgb_matrix_drivers.h"
#include "wait.h"

#define ISSI_ADDR_DEFAULT 0x6C

#define ISSI_COMMANDREGISTER 0xFE
#define ISSI_COMMANDREGISTER_WRITELOCK 0xFF
#define ISSI_INTERRUPTMASKREGISTER 0xF0
#define ISSI_INTERRUPTSTATUSREGISTER 0xF1

#define ISSI_PAGE_PWM 0x00         // PG0
#define ISSI_PAGE_PWM_CONTROL 0x01 // PG1

#define ISSI_PAGE_AUTOBREATH 0x02 // PG2
#define ISSI_PAGE_FUNCTION 0x03   // PG3

#define ISSI_REG_CONFIGURATION 0x00 // PG3
#define ISSI_REG_GLOBALCURRENT 0x01 // PG3
#define ISSI_REG_RESET 0x11         // PG3
#define ISSI_REG_SWPULLUP 0x0F      // PG3
#define ISSI_REG_CSPULLUP 0x10      // PG3

#ifndef ISSI_TIMEOUT
#    define ISSI_TIMEOUT 100
#endif

#ifndef ISSI_PERSISTENCE
#    define ISSI_PERSISTENCE 0
#endif

#ifndef ISSI_PWM_FREQUENCY
#    define ISSI_PWM_FREQUENCY 0b000
#endif

#ifndef ISSI_SWPULLUP
#    define ISSI_SWPULLUP PUR_0R
#endif

#ifndef ISSI_CSPULLUP
#    define ISSI_CSPULLUP PUR_0R
#endif

#ifndef ISSI_GLOBALCURRENT
#    define ISSI_GLOBALCURRENT 0x80
#endif

const uint8_t i2c_addresses[DRIVER_COUNT] = {
    IS31FL3763_I2C_ADDRESS_1,
    IS31FL3763_I2C_ADDRESS_2,
};

uint8_t g_twi_transfer_buffer[20];

uint8_t g_pwm_buffer[DRIVER_COUNT][328];
bool    g_pwm_buffer_update_required[DRIVER_COUNT] = {false};

// Frames go out from a driver thread: an I2C transfer blocks only the thread
// that makes it, so the main loop keeps scanning while a frame is on the bus
// (about 9 ms with every block changed).
//
// g_pwm_buffer belongs to the main thread, which draws into it. At flush the
// main thread waits until the previous frame is out, copies the changed blocks
// into g_pwm_sent and marks them in pending_blocks, then hands both to the
// thread. The thread sends them and hands back. Only one side touches the
// shared state at a time, and every other bus access happens on the main
// thread while the thread is idle, so no lock is needed.
//
// g_pwm_sent holds what each chip has received, or is receiving, so unchanged
// blocks are skipped. Invalid after init or invalidation, when the chip's PWM
// registers are unknown.
static uint8_t  g_pwm_sent[DRIVER_COUNT][328];
static bool     g_pwm_sent_valid[DRIVER_COUNT] = {false};
static uint32_t pending_blocks[DRIVER_COUNT];

static BSEMAPHORE_DECL(frame_ready, true);
static BSEMAPHORE_DECL(frame_done, false);

// Stack for i2c_transmit() and the ChibiOS I2C calls; the data goes through
// tx_buffer, not the stack. The Halo75 V2 thread used about 150 bytes for the
// same calls; the rest covers the I2C error path.
#define FLUSH_THREAD_STACK_SIZE 320
static THD_WORKING_AREA(flush_thread_area, FLUSH_THREAD_STACK_SIZE);

uint8_t g_led_control_registers[DRIVER_COUNT][24]             = {0};
bool    g_led_control_registers_update_required[DRIVER_COUNT] = {false};

void is31fl3763_write_register(uint8_t index, uint8_t reg, uint8_t data) {
#if ISSI_PERSISTENCE > 0
    for (uint8_t i = 0; i < ISSI_PERSISTENCE; i++) {
        if (i2c_write_register(i2c_addresses[index] << 1, reg, &data, 1, ISSI_TIMEOUT) != 0) {
            return;
        }
    }
#else
    i2c_write_register(i2c_addresses[index] << 1, reg, &data, 1, ISSI_TIMEOUT);
#endif
}

uint8_t PWM_H_Tab[14][12] = {
    {0x01, 0x02, 0x04, 0x05, 0x07, 0x08, 0x0A, 0x0B, 0X0D, 0X0E, 0X10, 0X11}, {0X13, 0X14, 0X16, 0X17, 0X19, 0X1A, 0X1C, 0X1D, 0X1F, 0X20, 0X22, 0X23}, {0X25, 0X26, 0X28, 0X29, 0X2B, 0X2C, 0X2E, 0X2F, 0X31, 0X32, 0X34, 0X35}, {0X37, 0X38, 0X3A, 0X3B, 0X3D, 0X3E, 0X40, 0X41, 0X43, 0X44, 0X46, 0X47}, {0X49, 0X4A, 0X4C, 0X4D, 0X4F, 0X50, 0X52, 0X53, 0X55, 0X56, 0X58, 0X59}, {0X5B, 0X5C, 0X5E, 0X5F, 0X61, 0X62, 0X64, 0X65, 0X67, 0X68, 0X6A, 0X6B}, {0X6D, 0X6E, 0X70, 0X71, 0X73, 0X74, 0X76, 0X77, 0X79, 0X7A, 0X7C, 0X7D},
    {0X7F, 0X80, 0X82, 0X83, 0X85, 0X86, 0X88, 0X89, 0X8B, 0X8C, 0X8E, 0X8F}, {0x91, 0x92, 0x94, 0x95, 0x97, 0x98, 0x9A, 0x9B, 0X9D, 0X9E, 0XA0, 0XA1}, {0XA3, 0XA4, 0XA6, 0XA7, 0XA9, 0XAA, 0XAC, 0XAD, 0XAF, 0XB0, 0XB2, 0XB3}, {0XB5, 0XB6, 0XB8, 0XB9, 0XBB, 0XBC, 0XBE, 0XBF, 0XC1, 0XC2, 0XC4, 0XC5}, {0XC7, 0XC8, 0XCA, 0XCB, 0XCD, 0XCE, 0XD0, 0XD1, 0XD3, 0XD4, 0XD6, 0XD7}, {0XD9, 0XDA, 0XDC, 0XDD, 0XDF, 0XE0, 0XE2, 0XE3, 0XE5, 0XE6, 0XE8, 0XE9}, {0XEB, 0XEC, 0XEE, 0XEF, 0XF1, 0XF2, 0XF4, 0XF5, 0XF7, 0XF8, 0XFA, 0XFB},
};

#define ISSI_BLOCK_SIZE 18
// Blocks 0-13 are on page 0 at buffer offset 0, blocks 14-17 on page 1 at
// buffer offset 0x100.
#define ISSI_PAGE0_BLOCKS 14
#define ISSI_PAGE1_BLOCKS 4
#define ISSI_PAGE1_OFFSET 0x100
// A whole page (252 bytes) takes about 4 ms on this bus; ISSI_TIMEOUT (1 ms)
// only fits single registers.
#define ISSI_RUN_TIMEOUT 20

// Sends of one chip's frame before the thread gives up and leaves the retry to
// the next flush.
#define FRAME_ATTEMPTS 3

// Register address followed by up to one page of PWM data.
static uint8_t tx_buffer[1 + ISSI_PAGE0_BLOCKS * ISSI_BLOCK_SIZE];

// Whether a chip did not acknowledge the last frame. Written by the flush
// thread before it hands back.
static bool last_frame_failed;

// Sends the pending blocks of one page from g_pwm_sent. The page is selected
// once, and only when it has a pending block. Consecutive blocks go out as one
// transfer: the chip auto-increments the register address, and every transfer
// adds a start, the address and the register byte. Returns whether every write
// was acknowledged.
static bool send_page(uint8_t index, uint8_t page, uint16_t offset, uint8_t first_block, uint8_t blocks) {
    const uint32_t pending       = pending_blocks[index] >> first_block;
    const uint8_t  address       = i2c_addresses[index] << 1;
    bool           page_selected = false;
    bool           ok            = true;
    uint8_t        block         = 0;

    while (block < blocks) {
        if (!(pending & (1UL << block))) {
            block++;
            continue;
        }

        uint8_t first = block;
        do {
            block++;
        } while (block < blocks && (pending & (1UL << block)));

        if (!page_selected) {
            const uint8_t unlock = 0xC5;
            ok &= i2c_write_register(address, ISSI_COMMANDREGISTER_WRITELOCK, &unlock, 1, ISSI_TIMEOUT) == I2C_STATUS_SUCCESS;
            ok &= i2c_write_register(address, ISSI_COMMANDREGISTER, &page, 1, ISSI_TIMEOUT) == I2C_STATUS_SUCCESS;
            page_selected = true;
        }

        const uint8_t  reg    = first * ISSI_BLOCK_SIZE;
        const uint16_t length = (block - first) * ISSI_BLOCK_SIZE;
        tx_buffer[0]          = reg;
        memcpy(&tx_buffer[1], &g_pwm_sent[index][offset + reg], length);
        ok &= i2c_transmit(address, tx_buffer, length + 1, ISSI_RUN_TIMEOUT) == I2C_STATUS_SUCCESS;
    }

    return ok;
}

static THD_FUNCTION(flush_thread, arg) {
    (void)arg;

    while (true) {
        chBSemWait(&frame_ready);

        bool failed = false;
        for (uint8_t i = 0; i < DRIVER_COUNT; i++) {
            if (!pending_blocks[i]) {
                continue;
            }
            // Retry here first: no further flush may come (a final black
            // frame before suspend, an effect that stopped rendering).
            bool ok = false;
            for (uint8_t attempt = 0; attempt < FRAME_ATTEMPTS && !ok; attempt++) {
                ok = send_page(i, ISSI_PAGE_PWM, 0, 0, ISSI_PAGE0_BLOCKS);
                ok &= send_page(i, ISSI_PAGE_PWM_CONTROL, ISSI_PAGE1_OFFSET, ISSI_PAGE0_BLOCKS, ISSI_PAGE1_BLOCKS);
            }
            is31fl3763_write_register(i, 0xFD, 0x00);
            pending_blocks[i] = 0;
            if (!ok) {
                // The chip's PWM registers are unknown: send the whole frame
                // again on the next flush. The main thread reads these flags
                // only after frame_done, or sets them itself.
                g_pwm_sent_valid[i]             = false;
                g_pwm_buffer_update_required[i] = true;
                failed                          = true;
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

// Copies the changed blocks of one chip into g_pwm_sent and marks them
// pending. Main thread, with the flush thread idle.
static void queue_changed_blocks(uint8_t index) {
    for (uint8_t block = 0; block < ISSI_PAGE0_BLOCKS + ISSI_PAGE1_BLOCKS; block++) {
        const uint16_t pos  = block < ISSI_PAGE0_BLOCKS ? block * ISSI_BLOCK_SIZE : ISSI_PAGE1_OFFSET + (block - ISSI_PAGE0_BLOCKS) * ISSI_BLOCK_SIZE;
        uint8_t       *data = &g_pwm_buffer[index][pos];
        uint8_t       *sent = &g_pwm_sent[index][pos];

        if (g_pwm_sent_valid[index] && memcmp(data, sent, ISSI_BLOCK_SIZE) == 0) {
            continue;
        }
        memcpy(sent, data, ISSI_BLOCK_SIZE);
        pending_blocks[index] |= 1UL << block;
    }
    g_pwm_sent_valid[index] = true;
}

void is31fl3763_init_drivers(void) {
    // Init runs again on wake. The flush thread must be idle before the main
    // thread uses the bus; it is created once.
    static bool flush_thread_started;
    if (flush_thread_started) {
        nuphy_led_driver_wait_idle();
    }

    i2c_init();

    for (uint8_t i = 0; i < DRIVER_COUNT; i++) {
        is31fl3763_init(i);
    }

    for (int i = 0; i < DRIVER_COUNT; i++) {
        is31fl3763_set_led_control_register(i, true, true, true);
    }

    for (uint8_t i = 0; i < DRIVER_COUNT; i++) {
        is31fl3763_update_led_control_registers(i);
    }

    if (!flush_thread_started) {
        flush_thread_started = true;
        // Above the main thread, which never sleeps: the flush thread must run
        // as soon as a transfer completes, and it gives the CPU back while the
        // next one is on the bus.
        chThdCreateStatic(flush_thread_area, sizeof(flush_thread_area), NORMALPRIO + 1, flush_thread, NULL);
    }
}

void is31fl3763_init(uint8_t index) {
    uint8_t i, j;

    is31fl3763_write_register(index, ISSI_COMMANDREGISTER_WRITELOCK, 0xC5);
    is31fl3763_write_register(index, ISSI_COMMANDREGISTER, ISSI_PAGE_PWM);

    for (i = 0; i < 14; i++) {
        for (j = 0; j < 12; j++) {
            is31fl3763_write_register(index, PWM_H_Tab[i][j], 0X00);
        }
    }

    is31fl3763_write_register(index, ISSI_COMMANDREGISTER_WRITELOCK, 0xC5);
    is31fl3763_write_register(index, ISSI_COMMANDREGISTER, ISSI_PAGE_PWM_CONTROL);

    for (i = 0; i < 4; i++) {
        for (j = 0; j < 12; j++) {
            is31fl3763_write_register(index, PWM_H_Tab[i][j], 0X00);
        }
    }

    is31fl3763_write_register(index, ISSI_COMMANDREGISTER_WRITELOCK, 0xC5);
    is31fl3763_write_register(index, ISSI_COMMANDREGISTER, ISSI_PAGE_PWM_CONTROL);
    is31fl3763_write_register(index, 0x62, 0x66);
    is31fl3763_write_register(index, 0x61, ISSI_GLOBALCURRENT);
    is31fl3763_write_register(index, 0x60, 0x09);

    is31fl3763_write_register(index, 0x63, 0x00);

    for (uint8_t sl_set = 0x49; sl_set <= 0x5A; sl_set++) {
        is31fl3763_write_register(index, sl_set, 0x80);
    }
    is31fl3763_write_register(index, 0xFD, 0x00);

    wait_ms(10);
    // Initialization cleared hardware PWM, but the buffered colors are retained.
    g_pwm_buffer_update_required[index] = true;
    g_pwm_sent_valid[index]             = false;
}

void is31fl3763_set_color(int index, uint8_t red, uint8_t green, uint8_t blue) {
    is31_led led;

    if (index >= 0 && index < RGB_MATRIX_LED_COUNT) {
        memcpy_P(&led, &g_is31_leds[index], sizeof(led));

        uint8_t *pwm = g_pwm_buffer[led.driver];
        if (pwm[led.r] == red && pwm[led.g] == green && pwm[led.b] == blue) {
            return;
        }

        pwm[led.r] = red;
        pwm[led.g] = green;
        pwm[led.b] = blue;
        g_pwm_buffer_update_required[led.driver] = true;
    }
}

void is31fl3763_set_color_all(uint8_t red, uint8_t green, uint8_t blue) {
    for (int i = 0; i < RGB_MATRIX_LED_COUNT; i++) {
        is31fl3763_set_color(i, red, green, blue);
    }
}

void is31fl3763_set_led_control_register(uint8_t index, bool red, bool green, bool blue) {
    is31_led led;
    memcpy_P(&led, &g_is31_leds[index], sizeof(led));

    uint8_t control_register_r = led.r / 8;
    uint8_t control_register_g = led.g / 8;
    uint8_t control_register_b = led.b / 8;
    uint8_t bit_r              = led.r % 8;
    uint8_t bit_g              = led.g % 8;
    uint8_t bit_b              = led.b % 8;

    if (red) {
        g_led_control_registers[led.driver][control_register_r] |= (1 << bit_r);
    } else {
        g_led_control_registers[led.driver][control_register_r] &= ~(1 << bit_r);
    }
    if (green) {
        g_led_control_registers[led.driver][control_register_g] |= (1 << bit_g);
    } else {
        g_led_control_registers[led.driver][control_register_g] &= ~(1 << bit_g);
    }
    if (blue) {
        g_led_control_registers[led.driver][control_register_b] |= (1 << bit_b);
    } else {
        g_led_control_registers[led.driver][control_register_b] &= ~(1 << bit_b);
    }

    g_led_control_registers_update_required[led.driver] = true;
}

void is31fl3763_update_led_control_registers(uint8_t index) {
    if (g_led_control_registers_update_required[index]) {
        is31fl3763_write_register(index, ISSI_COMMANDREGISTER_WRITELOCK, 0xC5);
        is31fl3763_write_register(index, ISSI_COMMANDREGISTER, 0x01);
        for (int i = 0; i < 24; i++) {
            is31fl3763_write_register(index, i, g_led_control_registers[index][i]);
        }
    }
    g_led_control_registers_update_required[index] = false;
}

void nuphy_led_driver_invalidate(void) {
    is31fl3763_invalidate_pwm();
}

void is31fl3763_invalidate_pwm(void) {
    for (uint8_t i = 0; i < DRIVER_COUNT; i++) {
        g_pwm_buffer_update_required[i] = true;
        g_pwm_sent_valid[i]             = false;
    }
}

// Hands the changed blocks to the flush thread and returns without waiting for
// the bus. A frame still being sent is waited for first, so every frame that
// is handed over goes out whole.
void is31fl3763_flush(void) {
    bool dirty = false;
    for (uint8_t i = 0; i < DRIVER_COUNT; i++) {
        dirty |= g_pwm_buffer_update_required[i];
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
    for (uint8_t i = 0; i < DRIVER_COUNT; i++) {
        if (g_pwm_buffer_update_required[i]) {
            queue_changed_blocks(i);
            g_pwm_buffer_update_required[i] = false;
        }
    }
    chBSemSignal(&frame_ready);
}

const rgb_matrix_driver_t rgb_matrix_driver = {
    .init          = is31fl3763_init_drivers,
    .flush         = is31fl3763_flush,
    .set_color     = is31fl3763_set_color,
    .set_color_all = is31fl3763_set_color_all,
};
