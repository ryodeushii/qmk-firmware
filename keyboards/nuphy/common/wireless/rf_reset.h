// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdint.h>

typedef enum {
    RF_RESET_IDLE,
    RF_RESET_PRE_DELAY,
    RF_RESET_HELD_LOW,
    RF_RESET_SETTLING,
} rf_reset_phase_t;

static inline rf_reset_phase_t rf_reset_next_phase(rf_reset_phase_t phase, uint32_t elapsed_ms) {
    switch (phase) {
        case RF_RESET_PRE_DELAY:
            return elapsed_ms >= 100 ? RF_RESET_HELD_LOW : phase;
        case RF_RESET_HELD_LOW:
            return elapsed_ms >= 50 ? RF_RESET_SETTLING : phase;
        case RF_RESET_SETTLING:
            return elapsed_ms >= 50 ? RF_RESET_IDLE : phase;
        case RF_RESET_IDLE:
            return phase;
    }
    return phase;
}
