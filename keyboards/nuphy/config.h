// Copyright 2026 Ryodeushii
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// Brightness range shared by every NuPhy board: keys, side and ambient lights.
// Side and ambient levels derive from these (see NUPHY_SIDE_LEVEL in
// common/config/config.h): 7 steps of 37, the last one capped at 255.
#define RGB_MATRIX_MAXIMUM_BRIGHTNESS 255
#define RGB_MATRIX_VAL_STEP 37
