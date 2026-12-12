// Copyright 2026 Ryodeushii
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// Mark the next driver flush as a rendered frame. Its changed PWM blocks are
// then sent by the driver's flush thread instead of in one blocking burst.
void halo75_rgb_defer_next_flush(void);

// nuphy_rgb_flush_now() (common/keyboard.h) sends every changed block before
// returning, and returns with no I2C transfer in flight.
