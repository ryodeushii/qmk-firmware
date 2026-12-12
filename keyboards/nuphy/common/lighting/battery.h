#pragma once

#include <stdint.h>

// Sets one LED of the battery strip; index 0 is the first LED of the bar.
typedef void (*nuphy_battery_led_set_t)(uint8_t index, uint8_t r, uint8_t g, uint8_t b);

// Battery check: the whole strip in the level color.
void nuphy_battery_level_show(uint8_t percent, uint8_t led_count, nuphy_battery_led_set_t set_led);

// Charging: the bar fills up to the level LED by LED, holds, fades out and
// repeats; at 100% it stays lit and breathes gently.
void nuphy_battery_charging_show(uint8_t percent, uint8_t led_count, nuphy_battery_led_set_t set_led);
