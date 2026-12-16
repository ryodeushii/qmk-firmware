// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <stdbool.h>
#include <stdint.h>

// On battery, the lights are dimmed below 10% and stay dimmed until the
// battery is back at 20% or the board is charging. The gap keeps a level that
// hovers around 10% from switching the brightness back and forth.
#define NUPHY_LOW_BATTERY_DIM_PERCENT 10
#define NUPHY_LOW_BATTERY_RESTORE_PERCENT 20

// One brightness setting that is capped while the lights are dimmed.
typedef struct {
    uint8_t user;    // what the user set; restored when dimming ends
    uint8_t applied; // what the setting holds while dimmed
} nuphy_dimmed_value_t;

// Whether the lights are dimmed after this battery reading.
static inline bool nuphy_low_battery_dimmed(bool dimmed, uint8_t percent, bool charging) {
    if (charging || percent >= NUPHY_LOW_BATTERY_RESTORE_PERCENT) {
        return false;
    }
    return dimmed || percent < NUPHY_LOW_BATTERY_DIM_PERCENT;
}

// The user's value behind a setting that reads `current`. While dimmed, a
// setting that still holds the applied value was not touched; any other value
// was set by the user since, and replaces the remembered one.
static inline uint8_t nuphy_dimmed_value_user(const nuphy_dimmed_value_t *value, bool dimmed, uint8_t current) {
    return dimmed && current == value->applied ? value->user : current;
}

// Remembers the user's value and returns what the setting holds while dimmed.
// `dimmed` tells whether the setting was already dimmed before this call.
static inline uint8_t nuphy_dimmed_value_apply(nuphy_dimmed_value_t *value, bool dimmed, uint8_t current, uint8_t cap) {
    value->user    = nuphy_dimmed_value_user(value, dimmed, current);
    value->applied = value->user < cap ? value->user : cap;
    return value->applied;
}

// Dims or restores the key, side and ambient brightness for a stable battery
// reading.
void nuphy_low_battery_dim_task(uint8_t percent, bool charging);

// Replaces dimmed side and ambient brightness values with the user's, for
// saving: dimming is temporary and must not reach the stored config.
void nuphy_low_battery_user_brightness(uint8_t *side_brightness, uint8_t *ambient_brightness);
