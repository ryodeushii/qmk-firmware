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
// Whether a frame is being sent. LED power is not switched on mid-frame.
bool nuphy_led_driver_busy(void);
// Forget what the chips hold, so the next flush sends every LED. Called when
// LED power comes back, since a frame sent while it was off did not land.
void nuphy_led_driver_invalidate(void);

// Switches the LED power on once a power-on deferred by a busy driver can go
// ahead. Main loop.
void led_pwr_task(void);
// Whether LED power-on waits for the driver. Drivers then hold new frames, so
// the one in flight can finish and the power can come up; it invalidates the
// chips anyway.
bool led_pwr_on_pending(void);
