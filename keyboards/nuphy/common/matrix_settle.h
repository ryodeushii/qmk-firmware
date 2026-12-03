// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "matrix.h"

#ifndef MATRIX_DEBOUNCE
#    define MATRIX_DEBOUNCE 10
#endif

// Count only failed polls, keeping the all-high path free of column packing
// and timeout accounting. With ten required highs, the 16th failure occurs
// within 160 polls; a final ten polls can qualify columns independently.
static inline __attribute__((always_inline)) matrix_row_t nuphy_matrix_unsettled_cols(bool (*cols_are_high)(void), matrix_row_t (*read_cols)(void)) {
    uint8_t failures_left = 16;
    for (uint8_t highs_left = MATRIX_DEBOUNCE; highs_left != 0;) {
        if (cols_are_high()) {
            --highs_left;
        } else if (--failures_left != 0) {
            highs_left = MATRIX_DEBOUNCE;
        } else {
            matrix_row_t unsettled = 0;
            for (uint8_t samples_left = MATRIX_DEBOUNCE; samples_left != 0; --samples_left) {
                unsettled |= read_cols(); // A low anywhere in this window invalidates the column.
            }
            return unsettled;
        }
    }
    return 0;
}

static inline matrix_row_t nuphy_matrix_keep_unsettled(matrix_row_t cols, matrix_row_t previous, matrix_row_t unsettled) {
    return unsettled ? ((cols & ~unsettled) | (previous & unsettled)) : cols;
}
