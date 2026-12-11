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

#include "i2c_master.h"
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

// PWM data goes out in 18-byte blocks: 14 on the PWM page, then 4 on the PWM
// control page, which the buffer keeps at offset 0x100.
#define PWM_BLOCK_SIZE 18
#define PWM_PAGE_BLOCKS 14
#define PWM_BLOCK_COUNT 18
#define ALL_PWM_BLOCKS ((1UL << PWM_BLOCK_COUNT) - 1)

// Blocks sent per main loop pass while a deferred frame drains. A block is
// three I2C transfers: write lock, page select, data.
#ifndef IS31FL3763_FLUSH_BLOCKS_PER_PASS
#    define IS31FL3763_FLUSH_BLOCKS_PER_PASS 1
#endif

uint8_t g_pwm_buffer[DRIVER_COUNT][328];

// One bit per PWM block.
// dirty: changed since the last flush. pending: flushed, not yet on the bus.
static uint32_t dirty_blocks[DRIVER_COUNT];
static uint32_t pending_blocks[DRIVER_COUNT];
static bool     defer_next_flush;

static uint8_t pwm_block(uint16_t reg) {
    return reg < 0x100 ? reg / PWM_BLOCK_SIZE : PWM_PAGE_BLOCKS + (reg - 0x100) / PWM_BLOCK_SIZE;
}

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

static void write_pwm_block(uint8_t index, uint8_t block) {
    const bool    control = block >= PWM_PAGE_BLOCKS;
    const uint8_t reg     = (control ? block - PWM_PAGE_BLOCKS : block) * PWM_BLOCK_SIZE;

    is31fl3763_write_register(index, ISSI_COMMANDREGISTER_WRITELOCK, 0xC5);
    is31fl3763_write_register(index, ISSI_COMMANDREGISTER, control ? ISSI_PAGE_PWM_CONTROL : ISSI_PAGE_PWM);
    i2c_write_register(i2c_addresses[index] << 1, reg, &g_pwm_buffer[index][control ? (reg | 0x100) : reg], PWM_BLOCK_SIZE, ISSI_TIMEOUT);
}

// Move changed blocks to the send queue. Blocks still queued from an earlier
// frame stay queued and will carry the newest data.
static void queue_dirty_blocks(void) {
    for (uint8_t i = 0; i < DRIVER_COUNT; i++) {
        pending_blocks[i] |= dirty_blocks[i];
        dirty_blocks[i] = 0;
    }
}

// Send up to `budget` queued blocks, lowest block first as the full-frame
// write did.
static void send_pending(uint8_t budget) {
    for (uint8_t i = 0; i < DRIVER_COUNT && budget; i++) {
        while (pending_blocks[i] && budget) {
            const uint8_t block = __builtin_ctzl(pending_blocks[i]);

            pending_blocks[i] &= ~(1UL << block);
            write_pwm_block(i, block);
            budget--;

            if (!pending_blocks[i]) {
                // The full-frame write ended each chip's update with this.
                is31fl3763_write_register(i, 0xFD, 0x00);
            }
        }
    }
}

void is31fl3763_init_drivers(void) {
    i2c_init();
    defer_next_flush = false;

    for (uint8_t i = 0; i < DRIVER_COUNT; i++) {
        is31fl3763_init(i);
    }

    for (int i = 0; i < DRIVER_COUNT; i++) {
        is31fl3763_set_led_control_register(i, true, true, true);
    }

    for (uint8_t i = 0; i < DRIVER_COUNT; i++) {
        is31fl3763_update_led_control_registers(i);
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
    dirty_blocks[index]   = ALL_PWM_BLOCKS;
    pending_blocks[index] = 0;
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
        dirty_blocks[led.driver] |= (1UL << pwm_block(led.r)) | (1UL << pwm_block(led.g)) | (1UL << pwm_block(led.b));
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

void is31fl3763_invalidate_pwm(void) {
    for (uint8_t i = 0; i < DRIVER_COUNT; i++) {
        dirty_blocks[i] = ALL_PWM_BLOCKS;
    }
}

void is31fl3763_defer_next_flush(void) {
    defer_next_flush = true;
}

void is31fl3763_flush_task(void) {
    send_pending(IS31FL3763_FLUSH_BLOCKS_PER_PASS);
}

void is31fl3763_flush_now(void) {
    defer_next_flush = false;
    queue_dirty_blocks();
    send_pending(UINT8_MAX);
}

void is31fl3763_flush(void) {
    if (defer_next_flush) {
        defer_next_flush = false;
        queue_dirty_blocks();
        return;
    }
    is31fl3763_flush_now();
}
