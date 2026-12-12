// Copyright 2023 Persama (@Persama)
// SPDX-License-Identifier: GPL-2.0-or-later
#include "rgb_matrix.h"
#include "common/config.h"
#include "side.h"
#include "timer.h"

extern const uint8_t side_speed_table[SIDE_MODE_COUNT][5];
extern const uint8_t side_light_table[NUPHY_SIDE_LEVEL_MAX + 1];
extern const uint8_t light_value_tab[101];
extern const uint8_t breathe_data_tab[BREATHE_TAB_LEN];
extern const uint8_t wave_data_tab[WAVE_TAB_LEN];
extern const uint8_t flow_rainbow_color_tab[FLOW_COLOR_TAB_LEN][3];
extern const uint8_t side_color_lib[9][3];
extern uint8_t       r_temp, g_temp, b_temp;
extern void          side_rgb_set_color(int index, uint8_t red, uint8_t green, uint8_t blue);

const uint8_t logo_led_index_tab[LOGO_LINE] = {
    5, 6, 7, 8, 9, 10, 11,
};

uint8_t  logo_play_point = 0;
uint8_t  logo_play_cnt   = 0;
uint32_t logo_play_timer = 0;

void ambient_brightness_control(uint8_t brighten) {
    if (brighten) {
        if (keyboard_config.lights.ambient_brightness >= NUPHY_SIDE_LEVEL_MAX) {
            return;
        } else
            keyboard_config.lights.ambient_brightness++;
    } else {
        if (keyboard_config.lights.ambient_brightness == 0) {
            return;
        } else
            keyboard_config.lights.ambient_brightness--;
    }
    save_config_to_eeprom();
}

void ambient_speed_control(uint8_t fast) {
    if ((keyboard_config.lights.ambient_speed) > LIGHT_SPEED_MAX) (keyboard_config.lights.ambient_speed) = LIGHT_SPEED_MAX / 2;

    if (fast) {
        if ((keyboard_config.lights.ambient_speed)) keyboard_config.lights.ambient_speed--;
    } else {
        if ((keyboard_config.lights.ambient_speed) < LIGHT_SPEED_MAX) keyboard_config.lights.ambient_speed++;
    }
    save_config_to_eeprom();
}

void ambient_color_control(uint8_t dir) {
    if (keyboard_config.lights.ambient_mode == SIDE_WAVE || keyboard_config.lights.ambient_mode == SIDE_BREATH || keyboard_config.lights.ambient_mode == SIDE_STATIC) {
        keyboard_config.lights.ambient_static_color.hue += dir ? RGB_MATRIX_HUE_STEP : (uint8_t)(-RGB_MATRIX_HUE_STEP);
        save_config_to_eeprom();
        return;
    }
}

void ambient_mode_control(uint8_t dir) {
    if (dir) {
        keyboard_config.lights.ambient_mode++;
        if (keyboard_config.lights.ambient_mode >= SIDE_MODE_COUNT) {
            keyboard_config.lights.ambient_mode = 0;
        }
    } else {
        if (keyboard_config.lights.ambient_mode > 0) {
            keyboard_config.lights.ambient_mode--;
        } else {
            keyboard_config.lights.ambient_mode = SIDE_MODE_COUNT - 1;
        }
    }
    logo_play_point = 0;
    save_config_to_eeprom();
}

void set_logo_rgb(uint8_t r, uint8_t g, uint8_t b) {
    for (int i = 5; i < 12; i++)
        side_rgb_set_color(i, r >> 2, g >> 2, b >> 2);
}

// Effects are already scaled by side_light_table, so they skip the indicator
// dimming in set_logo_rgb().
static void set_logo_effect_rgb(uint8_t r, uint8_t g, uint8_t b) {
    for (int i = 0; i < LOGO_LINE; i++)
        side_rgb_set_color(logo_led_index_tab[i], r, g, b);
}

static void logo_light_point_playing(uint8_t trend, uint8_t step, uint8_t len, uint8_t *point) {
    if (trend) {
        *point += step;
        if (*point >= len) *point -= len;
    } else {
        *point -= step;
        if (*point >= len) *point = len - (255 - *point) - 1;
    }
}

static void logo_count_rgb_light(uint8_t light_temp) {
    uint16_t temp;

    temp   = (light_temp)*r_temp + r_temp;
    r_temp = temp >> 8;

    temp   = (light_temp)*g_temp + g_temp;
    g_temp = temp >> 8;

    temp   = (light_temp)*b_temp + b_temp;
    b_temp = temp >> 8;
}

static void logo_wave_mode_show(void) {
    uint8_t play_index;

    //------------------------------
    if (logo_play_cnt <= side_speed_table[keyboard_config.lights.ambient_mode][keyboard_config.lights.ambient_speed])
        return;
    else
        logo_play_cnt -= side_speed_table[keyboard_config.lights.ambient_mode][keyboard_config.lights.ambient_speed];
    if (logo_play_cnt > 20) logo_play_cnt = 0;

    //------------------------------
    logo_light_point_playing(0, 1, WAVE_TAB_LEN, &logo_play_point);

    play_index = logo_play_point;

    logo_count_rgb_light(side_light_table[keyboard_config.lights.ambient_brightness]);

    for (int i = 0; i < LOGO_LINE; i++) {
        rgb_t rgb = nuphy_picker_hsv_rgb(keyboard_config.lights.ambient_static_color.hue, keyboard_config.lights.ambient_static_color.sat, 255);
        r_temp    = rgb.r;
        g_temp    = rgb.g;
        b_temp    = rgb.b;

        logo_light_point_playing(1, 12, WAVE_TAB_LEN, &play_index);
        logo_count_rgb_light(wave_data_tab[play_index]);

        logo_count_rgb_light(side_light_table[keyboard_config.lights.ambient_brightness]);

        side_rgb_set_color(logo_led_index_tab[i], r_temp, g_temp, b_temp);
    }
}

static void logo_rainbow_wave_mode_show(void) {
    if (logo_play_cnt <= side_speed_table[keyboard_config.lights.ambient_mode][keyboard_config.lights.ambient_speed])
        return;
    else
        logo_play_cnt -= side_speed_table[keyboard_config.lights.ambient_mode][keyboard_config.lights.ambient_speed];
    if (logo_play_cnt > 20) logo_play_cnt = 0;

    logo_play_point += NUPHY_RAINBOW_PHASE_STEP;

    for (uint8_t i = 0; i < LOGO_LINE; i++) {
        rgb_t rgb = nuphy_picker_hsv_rgb(nuphy_rainbow_hue(logo_play_point, i, LOGO_LINE), keyboard_config.lights.ambient_static_color.sat, 255);
        r_temp    = rgb.r;
        g_temp    = rgb.g;
        b_temp    = rgb.b;

        logo_count_rgb_light(side_light_table[keyboard_config.lights.ambient_brightness]);

        side_rgb_set_color(logo_led_index_tab[i], r_temp, g_temp, b_temp);
    }
}

static void logo_spectrum_mode_show(void) {
    if (logo_play_cnt <= side_speed_table[keyboard_config.lights.ambient_mode][keyboard_config.lights.ambient_speed])
        return;
    else
        logo_play_cnt -= side_speed_table[keyboard_config.lights.ambient_mode][keyboard_config.lights.ambient_speed];
    if (logo_play_cnt > 20) logo_play_cnt = 0;

    logo_light_point_playing(1, 1, FLOW_COLOR_TAB_LEN, &logo_play_point);

    r_temp = flow_rainbow_color_tab[logo_play_point][0];
    g_temp = flow_rainbow_color_tab[logo_play_point][1];
    b_temp = flow_rainbow_color_tab[logo_play_point][2];

    logo_count_rgb_light(side_light_table[keyboard_config.lights.ambient_brightness]);

    set_logo_effect_rgb(r_temp, g_temp, b_temp);
}

static void logo_breathe_mode_show(void) {
    static uint8_t play_point = 0;

    if (logo_play_cnt <= side_speed_table[keyboard_config.lights.ambient_mode][keyboard_config.lights.ambient_speed])
        return;
    else
        logo_play_cnt -= side_speed_table[keyboard_config.lights.ambient_mode][keyboard_config.lights.ambient_speed];
    if (logo_play_cnt > 20) logo_play_cnt = 0;

    logo_light_point_playing(0, 1, BREATHE_TAB_LEN, &play_point);

    rgb_t rgb = nuphy_picker_hsv_rgb(keyboard_config.lights.ambient_static_color.hue, keyboard_config.lights.ambient_static_color.sat, 255);

    r_temp = rgb.r;
    g_temp = rgb.g;
    b_temp = rgb.b;

    logo_count_rgb_light(breathe_data_tab[play_point]);
    logo_count_rgb_light(side_light_table[keyboard_config.lights.ambient_brightness]);

    set_logo_effect_rgb(r_temp, g_temp, b_temp);
}

static void logo_static_mode_show(void) {
    rgb_t rgb = nuphy_picker_hsv_rgb(keyboard_config.lights.ambient_static_color.hue, keyboard_config.lights.ambient_static_color.sat, 255);

    r_temp = rgb.r;
    g_temp = rgb.g;
    b_temp = rgb.b;

    logo_count_rgb_light(side_light_table[keyboard_config.lights.ambient_brightness]);

    set_logo_effect_rgb(r_temp, g_temp, b_temp);
}

static void logo_off_mode_show(void) {
    if (logo_play_cnt <= side_speed_table[keyboard_config.lights.ambient_mode][keyboard_config.lights.ambient_speed])
        return;
    else
        logo_play_cnt -= side_speed_table[keyboard_config.lights.ambient_mode][keyboard_config.lights.ambient_speed];
    if (logo_play_cnt > 20) logo_play_cnt = 0;

    r_temp = 0x00;
    g_temp = 0x00;
    b_temp = 0x00;

    for (int i = 0; i < LOGO_LINE; i++) {
        side_rgb_set_color(logo_led_index_tab[i], r_temp >> 2, g_temp >> 2, b_temp >> 2);
    }
}

void logo_led_loop(void) {
    logo_play_cnt += timer_elapsed32(logo_play_timer);
    logo_play_timer = timer_read32();

    switch (keyboard_config.lights.ambient_mode) {
        case SIDE_WAVE:
            logo_wave_mode_show();
            break;
        case SIDE_MIX:
            logo_spectrum_mode_show();
            break;
        case SIDE_BREATH:
            logo_breathe_mode_show();
            break;
        case SIDE_STATIC:
            logo_static_mode_show();
            break;
        case SIDE_OFF:
            logo_off_mode_show();
            break;
        case SIDE_RAINBOW_WAVE:
            logo_rainbow_wave_mode_show();
            break;
    }
}
