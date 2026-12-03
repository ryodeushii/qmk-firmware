// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include <stdbool.h>
#include "keyboards/nuphy/common/config/config.h"

void nuphy_debounce_set_windows(uint8_t press_ms, uint8_t release_ms) {
    keyboard_config.common.debounce_press_ms   = press_ms;
    keyboard_config.common.debounce_release_ms = release_ms;
}

void save_config_to_eeprom(void) {}
