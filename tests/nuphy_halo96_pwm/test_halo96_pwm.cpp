// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstring>
#include <mutex>

#include "gtest/gtest.h"

extern "C" {
#include "i2c_master.h"
#include "keyboards/nuphy/common/core/keyboard.h"
#include "keyboards/nuphy/common/drivers/is31fl3763.h"

const is31_led PROGMEM g_is31_leds[RGB_MATRIX_LED_COUNT] = {{0, 1, 2, 4}, {1, 1, 2, 4}};

extern uint8_t g_pwm_buffer[DRIVER_COUNT][328];
}

namespace {
// PWM registers: page 0 holds g_pwm_buffer[0..251], page 1 holds
// g_pwm_buffer[0x100..0x147].
constexpr unsigned kPage0Bytes  = 14 * 18;
constexpr unsigned kPage1Bytes  = 4 * 18;
constexpr unsigned kPage1Offset = 0x100;

// What one chip holds and how it was written. Registers change only on
// acknowledged writes.
struct Chip {
    uint8_t  page;
    uint8_t  regs[4][256];
    unsigned pwm_transfers;
    bool     failing;
};

// Written by the driver's flush thread, read by the test thread.
std::mutex chips_lock;
Chip       chips[DRIVER_COUNT];

int chip_index(uint8_t address) {
    if (address == (IS31FL3763_I2C_ADDRESS_1 << 1)) {
        return 0;
    }
    if (address == (IS31FL3763_I2C_ADDRESS_2 << 1)) {
        return 1;
    }
    return -1;
}

void write_regs(Chip& chip, uint8_t reg, const uint8_t* data, uint16_t length) {
    if (chip.page >= 4) {
        return;
    }
    for (uint16_t i = 0; i < length && reg + i < 256; i++) {
        chip.regs[chip.page][reg + i] = data[i];
    }
}

Chip snapshot(unsigned driver) {
    std::lock_guard<std::mutex> guard(chips_lock);
    return chips[driver];
}

void set_failing(unsigned driver, bool failing) {
    std::lock_guard<std::mutex> guard(chips_lock);
    chips[driver].failing = failing;
}

// Overwrites the chip's PWM registers, as if they were lost, so only a resend
// restores them.
void corrupt_pwm(unsigned driver) {
    std::lock_guard<std::mutex> guard(chips_lock);
    memset(chips[driver].regs[0], 0xAA, kPage0Bytes);
    memset(chips[driver].regs[1], 0xAA, kPage1Bytes);
}

void clear_transfers() {
    std::lock_guard<std::mutex> guard(chips_lock);
    for (auto& chip : chips) {
        chip.pwm_transfers = 0;
    }
}

bool holds_buffered_frame(unsigned driver) {
    const Chip chip = snapshot(driver);
    return memcmp(chip.regs[0], g_pwm_buffer[driver], kPage0Bytes) == 0 && memcmp(chip.regs[1], &g_pwm_buffer[driver][kPage1Offset], kPage1Bytes) == 0;
}

// Flushes and returns once the frame is on the bus.
void flush_and_wait() {
    is31fl3763_flush();
    nuphy_led_driver_wait_idle();
}
} // namespace

extern "C" bool led_pwr_on_pending(void) {
    return false;
}

extern "C" void i2c_init(void) {}

extern "C" i2c_status_t i2c_write_register(uint8_t address, uint8_t reg, const uint8_t* data, uint16_t length, uint16_t) {
    const int index = chip_index(address);
    if (index < 0) {
        return I2C_STATUS_ERROR;
    }

    std::lock_guard<std::mutex> guard(chips_lock);
    Chip&                       chip = chips[index];
    if (chip.failing) {
        return I2C_STATUS_ERROR;
    }
    if (reg == 0xFE && length == 1) {
        chip.page = *data;
    } else if (reg != 0xFF) {
        write_regs(chip, reg, data, length);
    }
    return I2C_STATUS_SUCCESS;
}

extern "C" i2c_status_t i2c_transmit(uint8_t address, const uint8_t* data, uint16_t length, uint16_t) {
    const int index = chip_index(address);
    if (index < 0 || length < 2) {
        return I2C_STATUS_ERROR;
    }

    std::lock_guard<std::mutex> guard(chips_lock);
    Chip&                       chip = chips[index];
    if (chip.failing) {
        return I2C_STATUS_ERROR;
    }
    write_regs(chip, data[0], &data[1], length - 1);
    ++chip.pwm_transfers;
    return I2C_STATUS_SUCCESS;
}

class Halo96Pwm : public testing::Test {
   protected:
    void SetUp() override {
        for (unsigned driver = 0; driver < DRIVER_COUNT; driver++) {
            set_failing(driver, false);
        }
        is31fl3763_init_drivers();
        is31fl3763_set_color_all(0, 0, 0);
        flush_and_wait();
        clear_transfers();
    }
};

TEST_F(Halo96Pwm, OnlyChangedDriverIsWrittenAndRepeatedColorsAreSkipped) {
    is31fl3763_set_color(0, 0, 30, 0);
    is31fl3763_set_color(1, 0, 0, 0);
    flush_and_wait();

    EXPECT_GT(snapshot(0).pwm_transfers, 0u);
    EXPECT_EQ(snapshot(0).regs[0][2], 30);
    EXPECT_EQ(snapshot(1).pwm_transfers, 0u);

    clear_transfers();
    is31fl3763_set_color(0, 0, 30, 0);
    flush_and_wait();
    EXPECT_EQ(snapshot(0).pwm_transfers, 0u);
}

TEST_F(Halo96Pwm, ReinitializingOneDriverResendsItsUnchangedColor) {
    is31fl3763_set_color(1, 0, 0, 45);
    flush_and_wait();
    clear_transfers();

    is31fl3763_init(1);
    flush_and_wait();

    EXPECT_EQ(snapshot(0).pwm_transfers, 0u);
    EXPECT_GT(snapshot(1).pwm_transfers, 0u);
    EXPECT_EQ(snapshot(1).regs[0][4], 45);
    EXPECT_TRUE(holds_buffered_frame(1));
}

TEST_F(Halo96Pwm, InvalidationForcesAnUnchangedBlackFrameOut) {
    for (unsigned driver = 0; driver < DRIVER_COUNT; driver++) {
        corrupt_pwm(driver);
    }

    nuphy_led_driver_invalidate();
    flush_and_wait();

    for (unsigned driver = 0; driver < DRIVER_COUNT; driver++) {
        EXPECT_GT(snapshot(driver).pwm_transfers, 0u);
        EXPECT_TRUE(holds_buffered_frame(driver));
        EXPECT_EQ(snapshot(driver).regs[0][1], 0);
        EXPECT_EQ(snapshot(driver).regs[0][2], 0);
        EXPECT_EQ(snapshot(driver).regs[0][4], 0);
    }
}

TEST_F(Halo96Pwm, FailedFrameIsResentWholeOnceTheBusRecovers) {
    set_failing(1, true);
    is31fl3763_set_color(1, 77, 0, 0);
    flush_and_wait();
    EXPECT_EQ(snapshot(1).pwm_transfers, 0u);

    // The chip's registers are unknown after the failure: anything may be in
    // them, not only the blocks that changed.
    set_failing(1, false);
    corrupt_pwm(1);
    flush_and_wait();

    EXPECT_EQ(snapshot(0).pwm_transfers, 0u);
    EXPECT_EQ(snapshot(1).regs[0][1], 77);
    EXPECT_TRUE(holds_buffered_frame(1));
}
