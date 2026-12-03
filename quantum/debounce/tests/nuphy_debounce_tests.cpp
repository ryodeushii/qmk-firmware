// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "debounce_test_common.h"

extern "C" void nuphy_debounce_set_windows(uint8_t press_ms, uint8_t release_ms);

TEST_F(DebounceTest, EarlyReleaseAllowsAnotherPressBeforeTheOldDeadline) {
    nuphy_debounce_set_windows(5, 10);
    addEvents({
        {0, {{0, 1, DOWN}}, {{0, 1, DOWN}}},
        {2, {{0, 1, UP}}, {}},
        {12, {}, {{0, 1, UP}}},
        {13, {{0, 1, DOWN}}, {{0, 1, DOWN}}},
        {20, {{0, 1, UP}}, {}},
        {30, {}, {{0, 1, UP}}},
    });
    runEvents();
}

TEST_F(DebounceTest, StableReleaseCannotBypassPressLockout) {
    nuphy_debounce_set_windows(10, 3);
    addEvents({
        {0, {{1, 0, DOWN}}, {{1, 0, DOWN}}},
        {1, {{1, 0, UP}}, {}},
        {10, {}, {{1, 0, UP}}},
    });
    runEvents();
}

TEST_F(DebounceTest, ChatterCancelsAQualifiedReleaseBeforePressLockoutEnds) {
    nuphy_debounce_set_windows(10, 3);
    addEvents({
        {0, {{2, 1, DOWN}}, {{2, 1, DOWN}}},
        {1, {{2, 1, UP}}, {}},
        {6, {{2, 1, DOWN}}, {}},
        {9, {{2, 1, UP}}, {}},
        {12, {}, {{2, 1, UP}}},
    });
    runEvents();
}

TEST_F(DebounceTest, ReleaseChatterRestartsOnlyTheAffectedKey) {
    nuphy_debounce_set_windows(5, 25);
    addEvents({
        {0, {{0, 1, DOWN}}, {{0, 1, DOWN}}},
        {1, {{0, 1, UP}}, {}},
        {5, {{0, 1, DOWN}, {0, 9, DOWN}}, {{0, 9, DOWN}}},
        {7, {{0, 9, UP}}, {}},
        {8, {{0, 1, UP}}, {}},
        {32, {}, {{0, 9, UP}}},
        {33, {{0, 1, DOWN}}, {}},
        {34, {{0, 1, UP}}, {}},
        {59, {}, {{0, 1, UP}}},
    });
    runEvents();
}

TEST_F(DebounceTest, ZeroReleaseSkipsOnlyTheReleaseWindow) {
    nuphy_debounce_set_windows(5, 0);
    addEvents({
        {0, {{3, 5, DOWN}}, {{3, 5, DOWN}}},
        {1, {{3, 5, UP}}, {}},
        {5, {}, {{3, 5, UP}}},
        {5, {{3, 5, DOWN}}, {{3, 5, DOWN}}},
        {12, {{3, 5, UP}}, {{3, 5, UP}}},
    });
    runEvents();
}

TEST_F(DebounceTest, ZeroWindowsReportBothEdgesInTheSameTick) {
    nuphy_debounce_set_windows(0, 0);
    addEvents({
        {0, {{0, 1, DOWN}}, {{0, 1, DOWN}}},
        {0, {{0, 1, UP}}, {{0, 1, UP}}},
    });
    runEvents();
}
