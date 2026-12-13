#pragma once

#include "quantum.h"

void housekeeping_task_nuphy(void);
void keyboard_post_init_nuphy(void);
bool rgb_matrix_indicators_nuphy(void);

void set_indicator_on_side(uint8_t r, uint8_t g, uint8_t b);
void set_side_rgb(uint8_t r, uint8_t g, uint8_t b);
void side_rgb_refresh(void);

// LED drivers that send frames from a thread (Halo75 V2, Halo96 V2) override
// these; the defaults in mcu_pwr.c do nothing.
// Returns once no frame is being sent. Called before LED power is cut.
void nuphy_led_driver_wait_idle(void);
// Forget what the chips hold, so the next flush sends every LED. Called when
// LED power comes back, since a frame sent while it was off did not land.
void nuphy_led_driver_invalidate(void);
