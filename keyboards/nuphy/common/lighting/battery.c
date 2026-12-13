#include "battery.h"

#include "common/config/config.h"
#include "timer.h"

#define BATTERY_FILL_MS 2000    // whole strip; a shorter bar fills at the same pace
#define BATTERY_HOLD_MS 700
#define BATTERY_FADE_OUT_MS 300
#define BATTERY_FULL_BREATHE_MS 3000
#define BATTERY_FULL_MIN_LEVEL 128
#define BATTERY_RESTART_GAP_MS 200 // not drawn for this long: start a new fill

static const uint8_t level_colors[5][3] = {
    {0xFF, 0x00, 0x00}, // 0-20%: red
    {0xFF, 0x6F, 0x00}, // 21-40%: orange
    {0xFF, 0xFF, 0x00}, // 41-60%: yellow
    {0x80, 0xFF, 0x00}, // 61-80%: yellow-green
    {0x00, 0xFF, 0x00}, // 81-100%: green
};

static const uint8_t *level_color(uint8_t percent) {
    if (percent <= 20) return level_colors[0];
    if (percent <= 40) return level_colors[1];
    if (percent <= 60) return level_colors[2];
    if (percent <= 80) return level_colors[3];
    return level_colors[4];
}

// level: 0-255 linear fade position; returns the color scaled by a quadratic
// curve and the battery indicator brightness setting.
static void set_scaled(nuphy_battery_led_set_t set_led, uint8_t index, const uint8_t *color, uint8_t level) {
    uint8_t  brightness = keyboard_config.custom.battery_indicator_brightness;
    uint32_t scale      = (uint32_t)level * level * (brightness > 100 ? 100 : brightness); // max 255*255*100

    set_led(index, color[0] * scale / (255u * 255u * 100u), color[1] * scale / (255u * 255u * 100u), color[2] * scale / (255u * 255u * 100u));
}

void nuphy_battery_level_show(uint8_t percent, uint8_t led_count, nuphy_battery_led_set_t set_led) {
    const uint8_t *color = level_color(percent);

    for (uint8_t i = 0; i < led_count; i++) {
        set_scaled(set_led, i, color, 255);
    }
}

void nuphy_battery_charging_show(uint8_t percent, uint8_t led_count, nuphy_battery_led_set_t set_led) {
    static uint32_t start_time = 0;
    static uint32_t last_time  = 0;

    if (timer_elapsed32(last_time) > BATTERY_RESTART_GAP_MS) {
        start_time = timer_read32();
    }
    last_time = timer_read32();

    const uint8_t *color   = level_color(percent);
    uint32_t       elapsed = timer_elapsed32(start_time);

    if (percent >= 100) {
        uint32_t t    = elapsed % BATTERY_FULL_BREATHE_MS;
        uint32_t half = BATTERY_FULL_BREATHE_MS / 2;
        uint32_t dip  = (t < half ? t : BATTERY_FULL_BREATHE_MS - t) * (255 - BATTERY_FULL_MIN_LEVEL) / half;

        for (uint8_t i = 0; i < led_count; i++) {
            set_scaled(set_led, i, color, 255 - dip);
        }
        return;
    }

    uint8_t lit = ((uint16_t)percent * led_count + 99) / 100;
    if (lit == 0) lit = 1;
    if (lit > led_count) lit = led_count;

    uint32_t step  = BATTERY_FILL_MS / led_count;
    uint32_t fill  = step * lit;
    uint32_t cycle = fill + BATTERY_HOLD_MS + BATTERY_FADE_OUT_MS;
    uint32_t t     = elapsed % cycle;

    for (uint8_t i = 0; i < led_count; i++) {
        uint8_t level = 0;

        if (i < lit) {
            if (t < fill) {
                uint32_t led_start = step * i;
                if (t >= led_start + step) {
                    level = 255;
                } else if (t > led_start) {
                    level = (t - led_start) * 255 / step;
                }
            } else if (t < fill + BATTERY_HOLD_MS) {
                level = 255;
            } else {
                level = 255 - (t - fill - BATTERY_HOLD_MS) * 255 / BATTERY_FADE_OUT_MS;
            }
        }
        set_scaled(set_led, i, color, level);
    }
}
