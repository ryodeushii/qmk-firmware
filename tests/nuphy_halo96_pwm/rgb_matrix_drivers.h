// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// RGB Matrix is not built into this test; the driver only needs the type of
// the rgb_matrix_driver it defines.
#pragma once

#include <stdint.h>

typedef struct {
    void (*init)(void);
    void (*set_color)(int index, uint8_t r, uint8_t g, uint8_t b);
    void (*set_color_all)(uint8_t r, uint8_t g, uint8_t b);
    void (*flush)(void);
} rgb_matrix_driver_t;

extern const rgb_matrix_driver_t rgb_matrix_driver;
