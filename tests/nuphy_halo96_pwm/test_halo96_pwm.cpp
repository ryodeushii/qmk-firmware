// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "gtest/gtest.h"

extern "C" {
#include "i2c_master.h"
#include "keyboards/nuphy/halo96v2/ansi/is31fl3763.h"

const is31_led PROGMEM g_is31_leds[RGB_MATRIX_LED_COUNT] = {{0, 1, 2, 4}, {1, 1, 2, 4}};
}

namespace {
struct PwmWrite {
    unsigned count;
    uint8_t  red;
    uint8_t  green;
    uint8_t  blue;
};

PwmWrite pwm_writes[DRIVER_COUNT];
uint8_t  selected_page[DRIVER_COUNT];
} // namespace

extern "C" void i2c_init(void) {}

extern "C" i2c_status_t i2c_write_register(uint8_t address, uint8_t reg, const uint8_t* data, uint16_t length, uint16_t) {
    if (address != (IS31FL3763_I2C_ADDRESS_1 << 1) && address != (IS31FL3763_I2C_ADDRESS_2 << 1)) {
        return I2C_STATUS_ERROR;
    }

    const unsigned driver = address == (IS31FL3763_I2C_ADDRESS_1 << 1) ? 0 : 1;
    if (reg == 0xFE && length == 1) {
        selected_page[driver] = *data;
    } else if (selected_page[driver] == 0 && reg == 0 && length > 4) {
        PwmWrite& write = pwm_writes[driver];
        ++write.count;
        write.red   = data[1];
        write.green = data[2];
        write.blue  = data[4];
    }
    return I2C_STATUS_SUCCESS;
}

class Halo96Pwm : public testing::Test {
   protected:
    void SetUp() override {
        is31fl3763_init_drivers();
        is31fl3763_set_color_all(0, 0, 0);
        is31fl3763_flush();
        ClearWrites();
    }

    void ClearWrites() {
        for (auto& write : pwm_writes) {
            write = {};
        }
    }
};

TEST_F(Halo96Pwm, OnlyChangedDriverIsWrittenAndRepeatedColorsAreSkipped) {
    is31fl3763_set_color(0, 0, 30, 0);
    is31fl3763_set_color(1, 0, 0, 0);
    is31fl3763_flush();

    EXPECT_GT(pwm_writes[0].count, 0u);
    EXPECT_EQ(pwm_writes[0].green, 30);
    EXPECT_EQ(pwm_writes[1].count, 0u);

    ClearWrites();
    is31fl3763_set_color(0, 0, 30, 0);
    is31fl3763_flush();
    EXPECT_EQ(pwm_writes[0].count, 0u);
}

TEST_F(Halo96Pwm, DeferredFlushSendsOneBlockPerTaskPassAndFlushNowDrainsTheRest) {
    is31fl3763_set_color(0, 0, 30, 0);
    is31fl3763_set_color(1, 0, 0, 45);
    is31fl3763_defer_next_flush();
    is31fl3763_flush();
    EXPECT_EQ(pwm_writes[0].count, 0u);
    EXPECT_EQ(pwm_writes[1].count, 0u);

    is31fl3763_flush_task();
    EXPECT_EQ(pwm_writes[0].count, 1u);
    EXPECT_EQ(pwm_writes[0].green, 30);
    EXPECT_EQ(pwm_writes[1].count, 0u);

    is31fl3763_flush_now();
    EXPECT_EQ(pwm_writes[0].count, 1u);
    EXPECT_EQ(pwm_writes[1].count, 1u);
    EXPECT_EQ(pwm_writes[1].blue, 45);

    // The deferral applies to one flush only.
    is31fl3763_set_color(0, 0, 31, 0);
    is31fl3763_flush();
    EXPECT_EQ(pwm_writes[0].count, 2u);
}

TEST_F(Halo96Pwm, ReinitializingOneDriverResendsItsUnchangedColor) {
    is31fl3763_set_color(1, 0, 0, 45);
    is31fl3763_flush();
    ClearWrites();

    is31fl3763_init(1);
    is31fl3763_flush();

    EXPECT_EQ(pwm_writes[0].count, 0u);
    EXPECT_GT(pwm_writes[1].count, 0u);
    EXPECT_EQ(pwm_writes[1].blue, 45);
}

TEST_F(Halo96Pwm, CanForceAnUnchangedBlackFrameAfterFlushing) {
    is31fl3763_invalidate_pwm();
    is31fl3763_flush();
    ClearWrites();

    is31fl3763_invalidate_pwm();
    is31fl3763_flush();

    for (const auto& write : pwm_writes) {
        EXPECT_GT(write.count, 0u);
        EXPECT_EQ(write.red, 0);
        EXPECT_EQ(write.green, 0);
        EXPECT_EQ(write.blue, 0);
    }
}
