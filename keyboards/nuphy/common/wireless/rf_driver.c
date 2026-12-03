/*
Copyright 2023 @ Nuphy <https://nuphy.com/> (Source from jincao1, extended by Nuphy)

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "host_driver.h"
#include "rf_driver.h"
#include "internal.h"
#include "rf_protocol.h"

DEV_INFO_STRUCT dev_info = {
    .rf_battery = 100,
    .link_mode  = LINK_USB,
    .rf_state   = RF_IDLE,
};

/* Host driver */
static uint8_t rf_keyboard_leds(void);
static void    rf_send_keyboard(report_keyboard_t *report);
static void    rf_send_nkro(report_nkro_t *report);
static void    rf_send_mouse(report_mouse_t *report);
static void    rf_send_extra(report_extra_t *report);

host_driver_t rf_host_driver = {rf_keyboard_leds, rf_send_keyboard, rf_send_nkro, rf_send_mouse, rf_send_extra};

void nuphy_wireless_get_status(nuphy_wireless_status_t *status) {
    if (status == NULL) return;

    status->link_mode    = dev_info.link_mode;
    status->rf_state     = dev_info.rf_state;
    status->rf_charge    = dev_info.rf_charge;
    status->rf_led       = dev_info.rf_led;
    status->rf_battery   = dev_info.rf_battery;
    status->sys_sw_state = dev_info.sys_sw_state;
}

void nuphy_wireless_set_active_link(uint8_t mode) {
    if (mode > LINK_USB) return;

    dev_info.link_mode = mode;
    if (mode != LINK_USB) {
        dev_info.rf_channel  = mode;
        dev_info.ble_channel = mode;
    }
}

void nuphy_wireless_set_system_mode(uint8_t mode) {
    dev_info.sys_sw_state = mode;
}

/**
 * @brief Uart auto nkey send
 */
static void uart_auto_nkey_send(uint8_t *now_bit_report, uint8_t size) {
    static uint8_t bytekb_report_buf[8] = {0};
    static uint8_t bitkb_report_buf[16] = {0};
    static uint8_t pre_bit_report[16]   = {0};

    uint8_t i, j, byte_index;
    uint8_t change_mask, offset_mask;
    uint8_t key_code = 0;

    bool f_byte_send = 0;
    bool f_bit_send  = 0;

    if (pre_bit_report[0] ^ now_bit_report[0]) {
        bytekb_report_buf[0] = now_bit_report[0];
        f_byte_send          = 1;
    }

    for (i = 1; i < size; i++) {
        change_mask = pre_bit_report[i] ^ now_bit_report[i];
        offset_mask = 1;
        for (j = 0; j < 8; j++) {
            if (change_mask & offset_mask) {
                if (now_bit_report[i] & offset_mask) {
                    for (byte_index = 2; byte_index < 8; byte_index++) {
                        if (bytekb_report_buf[byte_index] == 0) {
                            bytekb_report_buf[byte_index] = key_code;
                            f_byte_send                   = 1;
                            break;
                        }
                    }
                    if (byte_index >= 8) {
                        bitkb_report_buf[i] |= offset_mask;
                        f_bit_send = 1;
                    }
                } else {
                    for (byte_index = 2; byte_index < 8; byte_index++) {
                        if (bytekb_report_buf[byte_index] == key_code) {
                            bytekb_report_buf[byte_index] = 0;
                            f_byte_send                   = 1;
                            break;
                        }
                    }
                    if (byte_index >= 8) {
                        bitkb_report_buf[i] &= ~offset_mask;
                        f_bit_send = 1;
                    }
                }
            }
            key_code++;
            offset_mask <<= 1;
        }
    }
    memcpy(pre_bit_report, now_bit_report, 16);

    if (f_byte_send) rf_submit_report(CMD_RPT_BYTE_KB, bytekb_report_buf, sizeof(bytekb_report_buf));
    if (f_bit_send) rf_submit_report(CMD_RPT_BIT_KB, bitkb_report_buf, sizeof(bitkb_report_buf));
}

static uint8_t rf_keyboard_leds(void) {
    return dev_info.rf_led;
}

static void rf_send_keyboard(report_keyboard_t *report) {
    report->reserved = 0;
    rf_submit_report(CMD_RPT_BYTE_KB, &report->mods, 8);
}

static void rf_send_nkro(report_nkro_t *report) {
    uart_auto_nkey_send(&report->mods, 16); // only need 1 byte mod + 15 byte keys
}

static void rf_send_mouse(report_mouse_t *report) {
    rf_submit_report(CMD_RPT_MS, &report->buttons, 5);
}

static void rf_send_extra(report_extra_t *report) {
    if (report->report_id == REPORT_ID_CONSUMER) {
        rf_submit_report(CMD_RPT_CONSUME, (const uint8_t *)&report->usage, 2);
    } else if (report->report_id == REPORT_ID_SYSTEM) {
        rf_submit_report(CMD_RPT_SYS, (const uint8_t *)&report->usage, 2);
    }
}
