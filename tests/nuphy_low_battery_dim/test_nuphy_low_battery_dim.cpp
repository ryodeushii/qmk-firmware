// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "test_common.hpp"

extern "C" {
#include "keyboards/nuphy/common/lighting/low_battery_dim.h"
}

namespace {

const uint8_t kCap = 1;

} // namespace

TEST(NuphyLowBatteryDim, DimsBelowTenPercentAndRestoresAtTwenty) {
    bool dimmed = false;

    dimmed = nuphy_low_battery_dimmed(dimmed, 10, false);
    EXPECT_FALSE(dimmed);

    dimmed = nuphy_low_battery_dimmed(dimmed, 9, false);
    EXPECT_TRUE(dimmed);

    // A reading that climbs back over 10% must not switch the lights back.
    dimmed = nuphy_low_battery_dimmed(dimmed, 12, false);
    EXPECT_TRUE(dimmed);
    dimmed = nuphy_low_battery_dimmed(dimmed, 19, false);
    EXPECT_TRUE(dimmed);

    dimmed = nuphy_low_battery_dimmed(dimmed, 20, false);
    EXPECT_FALSE(dimmed);

    // Between the two limits the lights stay as they were: not dimmed.
    dimmed = nuphy_low_battery_dimmed(dimmed, 15, false);
    EXPECT_FALSE(dimmed);
}

TEST(NuphyLowBatteryDim, ChargingRestoresAndPreventsDimming) {
    EXPECT_FALSE(nuphy_low_battery_dimmed(true, 5, true));
    EXPECT_FALSE(nuphy_low_battery_dimmed(false, 5, true));
}

TEST(NuphyLowBatteryDim, UntouchedSettingGetsTheUserValueBack) {
    nuphy_dimmed_value_t value{};

    uint8_t setting = nuphy_dimmed_value_apply(&value, false, 5, kCap);
    EXPECT_EQ(setting, kCap);

    // Later passes keep the cap and the remembered value.
    setting = nuphy_dimmed_value_apply(&value, true, setting, kCap);
    EXPECT_EQ(setting, kCap);

    EXPECT_EQ(nuphy_dimmed_value_user(&value, true, setting), 5);
}

TEST(NuphyLowBatteryDim, ValueSetWhileDimmedReplacesTheRememberedOne) {
    nuphy_dimmed_value_t value{};

    uint8_t setting = nuphy_dimmed_value_apply(&value, false, 5, kCap);

    // The user raises the brightness: it is capped again, but remembered.
    setting = nuphy_dimmed_value_apply(&value, true, 3, kCap);
    EXPECT_EQ(setting, kCap);
    EXPECT_EQ(nuphy_dimmed_value_user(&value, true, setting), 3);

    // The user turns the lights off: that is kept, also after restoring.
    setting = nuphy_dimmed_value_apply(&value, true, 0, kCap);
    EXPECT_EQ(setting, 0);
    EXPECT_EQ(nuphy_dimmed_value_user(&value, true, setting), 0);
}

TEST(NuphyLowBatteryDim, SavingBeforeTheNextPassSeesTheNewUserValue) {
    nuphy_dimmed_value_t value{};

    nuphy_dimmed_value_apply(&value, false, 5, kCap);

    // A key raises the capped setting and saves at once, before the next pass.
    EXPECT_EQ(nuphy_dimmed_value_user(&value, true, 2), 2);
}

TEST(NuphyLowBatteryDim, SettingNotDimmedIsReadAsIs) {
    nuphy_dimmed_value_t value{};

    nuphy_dimmed_value_apply(&value, false, 5, kCap);

    // After restoring, the stale cap must not be mistaken for a dimmed value.
    EXPECT_EQ(nuphy_dimmed_value_user(&value, false, kCap), kCap);
}
