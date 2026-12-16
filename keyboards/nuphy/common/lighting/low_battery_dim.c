// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later
#include "low_battery_dim.h"

#include "common/config/config.h"
#include "rgb_matrix.h"

#define DIMMED_SIDE_LEVEL 1

static bool                 dimmed;
static nuphy_dimmed_value_t matrix_val;
static nuphy_dimmed_value_t side_level;
static nuphy_dimmed_value_t ambient_level;

void nuphy_low_battery_dim_task(uint8_t percent, bool charging) {
    const bool dim     = nuphy_low_battery_dimmed(dimmed, percent, charging);
    uint8_t   *val     = &rgb_matrix_config.hsv.v;
    uint8_t   *side    = &keyboard_config.lights.side_brightness;
    uint8_t   *ambient = &keyboard_config.lights.ambient_brightness;

    if (dim) {
        *val     = nuphy_dimmed_value_apply(&matrix_val, dimmed, *val, RGB_MATRIX_VAL_STEP);
        *side    = nuphy_dimmed_value_apply(&side_level, dimmed, *side, DIMMED_SIDE_LEVEL);
        *ambient = nuphy_dimmed_value_apply(&ambient_level, dimmed, *ambient, DIMMED_SIDE_LEVEL);
    } else if (dimmed) {
        *val     = nuphy_dimmed_value_user(&matrix_val, true, *val);
        *side    = nuphy_dimmed_value_user(&side_level, true, *side);
        *ambient = nuphy_dimmed_value_user(&ambient_level, true, *ambient);
    }
    dimmed = dim;
}

void nuphy_low_battery_user_brightness(uint8_t *side_brightness, uint8_t *ambient_brightness) {
    *side_brightness    = nuphy_dimmed_value_user(&side_level, dimmed, *side_brightness);
    *ambient_brightness = nuphy_dimmed_value_user(&ambient_level, dimmed, *ambient_brightness);
}
