/*
Copyright 2023 @ Nuphy <https://nuphy.com/>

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

#include <stdint.h>
#include <string.h>
#include "../debounce.h"
#include "../timer.h"
#include "internal.h"
#include "timing.h"
#include "rf_driver.h"
#include "rf_protocol.h"
#include "rf_frame.h"
#include "uart.h" // qmk uart.h
#include "rf_queue.h"
#include "rf_reset.h"
#include "ch.h"

enum {
    HOST_USB_TYPE = 0,
    HOST_BLE_TYPE,
    HOST_RF_TYPE,
};

#ifndef NUPHY_BLE_NAME
#    define NUPHY_BLE_NAME "NuPhy Keyboard"
#endif

#ifndef NUPHY_24G_NAME
#    define NUPHY_24G_NAME "NuPhy Keyboard Dongle"
#endif

USART_MGR_STRUCT Usart_Mgr;

bool     f_uart_ack        = 0;
bool     f_rf_read_data_ok = 0;
bool     f_rf_sts_sysc_ok  = 0;
bool     f_rf_new_adv_ok   = 0;
bool     f_rf_hand_ok      = 0;
bool     f_goto_sleep      = 0;
bool     f_wakeup_prepare  = 0;
uint16_t rf_link_show_time = 0;
uint16_t rf_linking_time   = 0;

uint8_t  func_tab[32]     = {0};
uint8_t  sync_lost        = 0;
uint8_t  disconnect_delay = 0;

static bool             reset_pending;
static rf_reset_phase_t reset_phase;
static uint32_t         reset_phase_started;
static uint32_t         status_sync_timer;
static bool             wakeup_pending;
static bool             dfu_pending;
static struct {
    bool    pending;
    uint8_t mode;
    uint8_t ack_count;
    uint8_t delay_ms;
} pending_link;

// Keep a debugger-visible diagnostic in profiles without a console.
static volatile uint32_t report_overflows;

extern host_driver_t *m_host_driver;
extern host_driver_t  rf_host_driver;
extern uint8_t         host_mode;
extern uint8_t         rf_blink_cnt;
extern uint32_t        no_act_time;
extern bool            f_send_channel;
extern bool            f_dial_sw_init_ok;

void    uart_init(uint32_t baud); // qmk uart.c
void    uart_send_bytes(uint8_t *Buffer, uint32_t Length);
uint8_t get_checksum(uint8_t *buf, uint8_t len);
void    uart_receive_pro(void);

static void set_ble_name_command(const char *name) {
    static const char profile_separator[] = "#";
    const uint8_t     name_len            = (uint8_t)strlen(name);
    const uint8_t     suffix_len          = sizeof(profile_separator) - 1;

    Usart_Mgr.TXDBuf[3] = name_len + suffix_len + 2;
    Usart_Mgr.TXDBuf[4] = 1;
    Usart_Mgr.TXDBuf[5] = name_len + suffix_len;
    memcpy(&Usart_Mgr.TXDBuf[6], name, name_len);
    memcpy(&Usart_Mgr.TXDBuf[6 + name_len], profile_separator, suffix_len);
    Usart_Mgr.TXDBuf[6 + name_len + suffix_len] = get_checksum(Usart_Mgr.TXDBuf + 4, Usart_Mgr.TXDBuf[3]);
}

static void set_utf16le_name_command(uint8_t cmd_type, const char *name) {
    const uint8_t name_len = (uint8_t)strlen(name);

    Usart_Mgr.TXDBuf[3] = name_len * 2 + 2;
    Usart_Mgr.TXDBuf[4] = Usart_Mgr.TXDBuf[3];
    Usart_Mgr.TXDBuf[5] = cmd_type;

    for (uint8_t i = 0; i < name_len; i++) {
        Usart_Mgr.TXDBuf[6 + i * 2] = name[i];
    }

    Usart_Mgr.TXDBuf[6 + name_len * 2] = get_checksum(Usart_Mgr.TXDBuf + 4, Usart_Mgr.TXDBuf[3]);
}

static bool rf_reports_ready(void) {
    return !nuphy_rf_reset_in_progress() && f_dial_sw_init_ok && dev_info.link_mode != LINK_USB && dev_info.rf_state == RF_CONNECT;
}

void rf_submit_report(uint8_t cmd, const uint8_t *payload, uint8_t length) {
    if (dev_info.link_mode == LINK_USB) return;
    if (!rf_reports_submit(rf_reports_ready(), cmd, payload, length)) {
        ++report_overflows;
        dprintf("RF report queue overflow; releasing input state\n");
    }
}

// Handles one checked frame: 5A cmd ack len payload. Returns false for a
// command this firmware does not handle.
static bool rf_handle_frame(const uint8_t *frame, uint8_t frame_len, uint8_t payload_len) {
    const uint8_t  cmd     = frame[1];
    const uint8_t *payload = &frame[4];

    if (rf_frame_is_ack(frame, frame_len)) { // Only some commands send an ACK.
        f_uart_ack = 1;
    }

    Usart_Mgr.RXCmd = cmd;

    switch (cmd) {
        case CMD_HAND: {
            f_rf_hand_ok = 1;
            break;
        }

        case CMD_24G_SUSPEND: {
            f_goto_sleep = 1;
            break;
        }

        case CMD_NEW_ADV: {
            f_rf_new_adv_ok = 1;
            break;
        }

        case CMD_RF_STS_SYSC: {
            static uint8_t error_cnt = 0;

            // Status payload: link mode, rf state, led, charge, battery.
            if (payload_len < 5) break;

            if (dev_info.link_mode == payload[0]) {
                error_cnt = 0;

                dev_info.rf_state = payload[1];

                if ((dev_info.rf_state == RF_CONNECT) && ((payload[2] & 0xf8) == 0)) {
                    dev_info.rf_led = payload[2];
                }

                if ((payload[3] & 0xfc) == 0) dev_info.rf_charge = payload[3];

                if (payload[4] <= 100) dev_info.rf_battery = payload[4];
                if (dev_info.rf_battery > 0 && dev_info.rf_battery <= 100) {
                    extern void update_bat_pct_rgb(void);
                    update_bat_pct_rgb();
                }

            } else {
                if (dev_info.rf_state != RF_INVAILD) {
                    if (error_cnt >= 5) {
                        error_cnt      = 0;
                        f_send_channel = 1;
                    } else {
                        error_cnt++;
                    }
                }
            }

            f_rf_sts_sysc_ok = 1;
            break;
        }

        case CMD_READ_DATA: {
            // func_tab[4..6] hold the link settings read below.
            if (payload_len < 7) break;

            memcpy(func_tab, payload, payload_len < FUNC_VALID_LEN ? payload_len : FUNC_VALID_LEN);

            if (func_tab[4] <= LINK_USB) {
                dev_info.link_mode = func_tab[4];
            }

            if (func_tab[5] < LINK_USB) {
                dev_info.rf_channel = func_tab[5];
            }

            if ((func_tab[6] <= LINK_BT_3) && (func_tab[6] >= LINK_BT_1)) {
                dev_info.ble_channel = func_tab[6];
            }

            f_rf_read_data_ok = 1;
            break;
        }
        default:
            return false;
    }

    return true;
}

/**
 * @brief  Parsing the data received from the RF module.
 */
void rf_protocol_receive(void) {
    if (Usart_Mgr.RXDState != RX_Done) {
        return;
    }
    sync_lost = 0;

    // One receive batch can hold several frames: the ACK of a report is often
    // followed directly by a status reply. A malformed frame ends the batch,
    // because nothing after it can be told apart from its payload.
    const uint8_t *frame     = Usart_Mgr.RXDBuf;
    uint8_t        remaining = Usart_Mgr.RXDLen;
    uint8_t        state     = RX_Idle;

    while (remaining) {
        uint8_t frame_len;
        uint8_t payload_len;

        state = rf_frame_check(frame, remaining, &frame_len, &payload_len);
        if (state != RX_Done) {
            break;
        }
        state = rf_handle_frame(frame, frame_len, payload_len) ? RX_Idle : RX_CMD_ERR;

        frame += frame_len;
        remaining -= frame_len;
        // As at the start of a batch, bytes before a head byte are dropped.
        while (remaining && *frame != UART_HEAD) {
            frame++;
            remaining--;
        }
    }

    Usart_Mgr.RXDState = state;
    if (state == RX_Idle) {
        Usart_Mgr.RXDLen      = 0;
        Usart_Mgr.RXDOverTime = 0;
    }
}

/**
 * @brief  Uart send cmd.
 * @param  cmd: cmd.
 * @param  wait_ack: wait time for ack after sending.
 * @param  delayms: delay before sending.
 */
uint8_t uart_send_cmd(uint8_t cmd, uint8_t wait_ack, uint8_t delayms) {
    uint8_t i;
    if (nuphy_rf_reset_in_progress()) return TX_BUSY;
    wait_ms(delayms);

    memset(&Usart_Mgr.TXDBuf[0], 0, UART_MAX_LEN);

    Usart_Mgr.TXDBuf[0] = UART_HEAD;
    Usart_Mgr.TXDBuf[1] = cmd;
    Usart_Mgr.TXDBuf[2] = 0x00;

    switch (cmd) {
        case CMD_POWER_UP: {
            Usart_Mgr.TXDBuf[3] = 1;
            Usart_Mgr.TXDBuf[4] = 0;
            Usart_Mgr.TXDBuf[5] = 0;
            break;
        }
        case CMD_SNIF: {
            Usart_Mgr.TXDBuf[3] = 1;
            Usart_Mgr.TXDBuf[4] = 0;
            Usart_Mgr.TXDBuf[5] = 0;
            break;
        }
        case CMD_SLEEP: {
            Usart_Mgr.TXDBuf[3] = 1;
            Usart_Mgr.TXDBuf[4] = 0;
            Usart_Mgr.TXDBuf[5] = 0;
            break;
        }

        case CMD_HAND: {
            Usart_Mgr.TXDBuf[3] = 1;
            Usart_Mgr.TXDBuf[4] = 0;
            Usart_Mgr.TXDBuf[5] = 0;
            break;
        }

        case CMD_RF_STS_SYSC: {
            Usart_Mgr.TXDBuf[3] = 1;
            Usart_Mgr.TXDBuf[4] = dev_info.link_mode;
            Usart_Mgr.TXDBuf[5] = dev_info.link_mode;
            break;
        }

        case CMD_SET_LINK: {
            dev_info.rf_state   = RF_LINKING;
            Usart_Mgr.TXDBuf[3] = 1;
            Usart_Mgr.TXDBuf[4] = dev_info.link_mode;
            Usart_Mgr.TXDBuf[5] = dev_info.link_mode;

            rf_linking_time  = 0;
            disconnect_delay = 0xff;
            break;
        }

        case CMD_NEW_ADV: {
            dev_info.rf_state   = RF_PAIRING;
            Usart_Mgr.TXDBuf[3] = 2;
            Usart_Mgr.TXDBuf[4] = dev_info.link_mode;
            Usart_Mgr.TXDBuf[5] = 1;
            Usart_Mgr.TXDBuf[6] = dev_info.link_mode + 1;

            rf_linking_time  = 0;
            disconnect_delay = 0xff;
            f_rf_new_adv_ok  = 0;
            break;
        }

        case CMD_CLR_DEVICE: {
            Usart_Mgr.TXDBuf[3] = 1;
            Usart_Mgr.TXDBuf[4] = 0;
            Usart_Mgr.TXDBuf[5] = 0;
            break;
        }

        case CMD_SET_CONFIG: {
            Usart_Mgr.TXDBuf[3] = 1;
            Usart_Mgr.TXDBuf[4] = POWER_DOWN_DELAY;
            Usart_Mgr.TXDBuf[5] = POWER_DOWN_DELAY;
            break;
        }

        case CMD_SET_NAME: {
            set_ble_name_command(NUPHY_BLE_NAME);
            break;
        }

        case CMD_SET_24G_NAME: {
            set_utf16le_name_command(3, NUPHY_24G_NAME);
            break;
        }

        case CMD_READ_DATA: {
            Usart_Mgr.TXDBuf[3] = 2;
            Usart_Mgr.TXDBuf[4] = 0x00;
            Usart_Mgr.TXDBuf[5] = FUNC_VALID_LEN;
            Usart_Mgr.TXDBuf[6] = FUNC_VALID_LEN;
            break;
        }

        case CMD_WRITE_DATA: {
            func_tab[4] = dev_info.link_mode;
            func_tab[5] = dev_info.rf_channel;
            func_tab[6] = dev_info.ble_channel;

            Usart_Mgr.TXDBuf[3] = FUNC_VALID_LEN + 2;
            Usart_Mgr.TXDBuf[4] = 0;
            Usart_Mgr.TXDBuf[5] = FUNC_VALID_LEN;

            for (i = 0; i < FUNC_VALID_LEN; i++) {
                Usart_Mgr.TXDBuf[6 + i] = func_tab[i];
            }
            Usart_Mgr.TXDBuf[6 + i] = get_checksum(func_tab, FUNC_VALID_LEN);
            Usart_Mgr.TXDBuf[6 + i] += 0;
            Usart_Mgr.TXDBuf[6 + i] += FUNC_VALID_LEN;
            break;
        }

        case CMD_RF_DFU: {
            Usart_Mgr.TXDBuf[3] = 1;
            Usart_Mgr.TXDBuf[4] = 0;
            Usart_Mgr.TXDBuf[5] = 0;
            break;
        }

        default:
            break;
    }

    f_uart_ack = 0;
    uart_send_bytes(Usart_Mgr.TXDBuf, Usart_Mgr.TXDBuf[3] + 5);

    if (wait_ack) {
        while (wait_ack--) {
            wait_ms(1);
            uart_receive_pro();
            if (f_uart_ack || Usart_Mgr.RXCmd == cmd) return TX_OK;
        }
    } else {
        return TX_OK;
    }

    return TX_TIMEOUT;
}

/**
 * @brief RF module state sync.
 */
void dev_sts_sync(void) {
    static uint8_t link_state_temp = RF_DISCONNECT;

    if (reset_pending || nuphy_rf_reset_in_progress() || timer_elapsed32(status_sync_timer) < 200) return;
    status_sync_timer = timer_read32();

    if (f_send_channel) {
        f_send_channel = 0;
        uart_send_cmd(CMD_SET_LINK, 10, 10);
    }

    if (dev_info.link_mode == LINK_USB) {
        if (host_mode != HOST_USB_TYPE) {
            host_mode = HOST_USB_TYPE;
            break_all_key();
            host_set_driver(m_host_driver);
        }
        rf_blink_cnt = 0;
    } else {
        if (host_mode != HOST_RF_TYPE) {
            host_mode = HOST_RF_TYPE;
            break_all_key();
            host_set_driver(&rf_host_driver);
        }

        if (dev_info.rf_state != RF_CONNECT) {
            if (disconnect_delay >= 10) {
                rf_blink_cnt      = 3;
                rf_link_show_time = 0;
                link_state_temp   = dev_info.rf_state;
            } else {
                disconnect_delay++;
            }
        } else if (dev_info.rf_state == RF_CONNECT) {
            rf_linking_time  = 0;
            disconnect_delay = 0;
            rf_blink_cnt     = 0;

            if (link_state_temp != RF_CONNECT) {
                link_state_temp   = RF_CONNECT;
                rf_link_show_time = 0;
            }
        }
    }

    // The reply is parsed by the regular receive poll; waiting for it here
    // stalled the matrix scan for 1-2 ms on every sync, on USB as well.
    uart_send_cmd(CMD_RF_STS_SYSC, 0, 0);

    /* reset report repeat timer, might reduce repeat keys? */
    rf_reports_delay_repair();

    if (dev_info.link_mode != LINK_USB) {
        if (++sync_lost >= 5) {
            sync_lost     = 0;
            reset_pending = true;
        }
    }
}

// The wake pin stays low while a frame clocks out, then the module needs 200 us
// with the pin high before the next frame. Neither wait blocks the caller: a
// virtual timer raises the pin, and the next send waits only for what is left
// of the guard.
//
// The guard counts from the moment the pin actually went high. The timer can
// fire late, for example while the side LED bit-bang holds interrupts off, so a
// deadline computed when the frame was sent could let the next frame start
// with the pin barely high.
#define TX_GUARD_US 200

static virtual_timer_t wake_release_timer;
static volatile systime_t wake_released_at;
static bool               tx_started;

static void release_wake_pin(virtual_timer_t *timer, void *arg) {
    (void)timer;
    (void)arg;
    gpio_write_pin_high(NRF_WAKEUP_PIN);
    wake_released_at = chVTGetSystemTimeX();
}

// Wait until the previous frame's pin release and guard time have passed.
static void uart_tx_settle(void) {
    if (!tx_started) return;

    // The previous frame may still be clocking out; its timer releases the pin
    // when the hold time is over. A frame holds the pin for at most a few ms.
    const systime_t wait_start = chVTGetSystemTimeX();
    while (chVTIsArmed(&wake_release_timer)) {
        if (chTimeDiffX(wait_start, chVTGetSystemTimeX()) > TIME_MS2I(10)) {
            chVTReset(&wake_release_timer);
            gpio_write_pin_high(NRF_WAKEUP_PIN);
            wake_released_at = chVTGetSystemTimeX();
            break;
        }
    }

    const sysinterval_t high_for = chTimeDiffX(wake_released_at, chVTGetSystemTimeX());
    if (high_for < TIME_US2I(TX_GUARD_US)) {
        wait_us(TIME_I2US(TIME_US2I(TX_GUARD_US) - high_for));
    }
}

/**
 * @brief Uart send bytes.
 * @param Buffer data buf
 * @param Length data length
 */
void uart_send_bytes(uint8_t *Buffer, uint32_t Length) {
    Usart_Mgr.RXCmd = CMD_NULL; // reset before command sends.
    // Restrict to one command per ms for stability?
    if (timer_elapsed32(Usart_Mgr.TXLastCmdTm) < 1) {
        wait_ms(1);
    }
    uart_tx_settle();

    const uint32_t hold_us = 50 + Length * 30;

    gpio_write_pin_low(NRF_WAKEUP_PIN);
    wait_us(50);
    uart_transmit(Buffer, Length);
    chVTSet(&wake_release_timer, TIME_US2I(hold_us), release_wake_pin, NULL);
    tx_started            = true;
    Usart_Mgr.TXLastCmdTm = timer_read32();
}

/**
 * @brief get checksum.
 * @param buf data buf
 * @param len data length
 */
uint8_t get_checksum(uint8_t *buf, uint8_t len) {
    uint8_t i;
    uint8_t checksum = 0;

    for (i = 0; i < len; i++)
        checksum += *buf++;

    checksum ^= UART_HEAD;

    return checksum;
}

/**
 * @brief Uart send report.
 * @param report_type  report_type
 * @param report_buf  report_buf
 * @param report_size  report_size
 */
void uart_send_report(uint8_t report_type, const uint8_t *report_buf, uint8_t report_size) {
    Usart_Mgr.TXDBuf[0] = UART_HEAD;
    Usart_Mgr.TXDBuf[1] = report_type;
    Usart_Mgr.TXDBuf[2] = 0x01;
    Usart_Mgr.TXDBuf[3] = report_size;

    memcpy(&Usart_Mgr.TXDBuf[4], report_buf, report_size);
    Usart_Mgr.TXDBuf[4 + report_size] = get_checksum(&Usart_Mgr.TXDBuf[4], report_size);

    uart_send_bytes(&Usart_Mgr.TXDBuf[0], report_size + 5);
}

/**
 * @brief Uart receives data and processes it after completion.
 * @param may_block wait for the rest of a frame here; otherwise return and
 *                  read it on a later call, once the same time has passed.
 */
static void rf_uart_receive(bool may_block) {
    static bool      rcv_start = false;
    static uint32_t  rcv_timer = 0;
    static bool      rcv_seen  = false;
    static systime_t rcv_seen_at;

    // Process at most once every ms between last iteration/transaction sent.
    if (timer_elapsed32(Usart_Mgr.TXLastCmdTm) < 1 || timer_elapsed32(rcv_timer) < 1) return;

    // If there's any data, give the rest of the frame 200 us to arrive, then
    // process it all. If you don't do this, you may lose sync, and crash the board.
    if (uart_available()) {
        if (may_block) {
            wait_us(200);
        } else if (!rcv_seen) {
            rcv_seen    = true;
            rcv_seen_at = chVTGetSystemTimeX();
            return;
        } else if (chTimeDiffX(rcv_seen_at, chVTGetSystemTimeX()) < TIME_US2I(200)) {
            return;
        }
        rcv_seen = false;
        // Receiving serial data from RF module
        while (uart_available()) {
            uint8_t byte = uart_read();
            if (byte == UART_HEAD) { // valid UART transaction always begins with 0x5A
                rcv_start = true;
            }
            // only read in what's valid. and drop the rest.
            if (rcv_start && Usart_Mgr.RXDLen < UART_MAX_LEN) {
                Usart_Mgr.RXDBuf[Usart_Mgr.RXDLen++] = byte;
            }

            // don't do any waits in here, board seems to crash.
        }

        // Processing received serial port protocol
        if (rcv_start) {
            rcv_start          = false;
            Usart_Mgr.RXDState = RX_Done;
            rf_protocol_receive();
            Usart_Mgr.RXDLen = 0;
        }
    }
    rcv_timer = timer_read32();
}

void uart_receive_pro(void) {
    rf_uart_receive(true);
}

/**
 * @brief  RF uart initial.
 */
void rf_uart_init(void) {
    /* set uart buad as 460800 */
    uart_init(460800);

    /* Enable parity check */
    USART1->CR1 &= ~((uint32_t)USART_CR1_UE);
    USART1->CR1 |= USART_CR1_M0 | USART_CR1_PCE;
    USART1->CR1 |= USART_CR1_UE;

    /* set Rx and Tx pin pull up */
    GPIOB->OSPEEDR &= ~(GPIO_OSPEEDER_OSPEEDR6 | GPIO_OSPEEDER_OSPEEDR7);
    GPIOB->PUPDR |= (GPIO_PUPDR_PUPDR6_0 | GPIO_PUPDR_PUPDR7_0);
}

/**
 * @brief RF module initial.
 */
void rf_device_init(void) {
    uint8_t timeout = 10;

    f_rf_hand_ok = 0;
    while (timeout--) {
        uart_send_cmd(CMD_HAND, 0, 20);
        wait_ms(5);
        uart_receive_pro();
        // uart_receive_pro();
        if (f_rf_hand_ok) break;
    }

    timeout           = 10;
    f_rf_read_data_ok = 0;
    while (timeout--) {
        uart_send_cmd(CMD_READ_DATA, 0, 20);
        wait_ms(5);
        uart_receive_pro();
        // uart_receive_pro();
        if (f_rf_read_data_ok) break;
    }

    timeout          = 10;
    f_rf_sts_sysc_ok = 0;
    while (timeout--) {
        uart_send_cmd(CMD_RF_STS_SYSC, 0, 20);
        wait_ms(5);
        uart_receive_pro();
        // uart_receive_pro();
        if (f_rf_sts_sysc_ok) break;
    }

    uart_send_cmd(CMD_SET_NAME, 10, 20);
    uart_send_cmd(CMD_SET_24G_NAME, 10, 20);
}

void nuphy_rf_sync_status(void) {
    dev_sts_sync();
}

void nuphy_rf_transport_init(void) {
    rf_uart_init();
}

void nuphy_rf_device_init(void) {
    rf_device_init();
}

void nuphy_rf_repeat_reports(void) {
    if (rf_reports_ready()) {
        rf_reports_task(no_act_time);
    } else if (dev_info.link_mode != LINK_USB && dev_info.rf_state != RF_CONNECT && no_act_time > 100) {
        // Drop stale disconnected edges, but retain any pending overflow releases.
        clear_report_buffer_and_queue();
    }
}

bool nuphy_rf_reset_in_progress(void) {
    return reset_phase != RF_RESET_IDLE;
}

static void rf_reset_task(void) {
    if (reset_phase == RF_RESET_IDLE) {
        if (reset_pending && timer_elapsed32(status_sync_timer) >= 200) {
            reset_pending       = false;
            reset_phase         = RF_RESET_PRE_DELAY;
            reset_phase_started = timer_read32();
            status_sync_timer   = reset_phase_started;
            dev_info.rf_state   = RF_IDLE;
        }
        return;
    }

    const rf_reset_phase_t next = rf_reset_next_phase(reset_phase, timer_elapsed32(reset_phase_started));
    if (next == reset_phase) return;
    if (next == RF_RESET_HELD_LOW) gpio_write_pin_low(NRF_RESET_PIN);
    if (next == RF_RESET_SETTLING) gpio_write_pin_high(NRF_RESET_PIN);
    // Measure each phase from its actual GPIO transition, not the original deadline.
    reset_phase_started = timer_read32();
    reset_phase         = next;
}

void nuphy_rf_poll(void) {
    rf_reset_task();
    if (nuphy_rf_reset_in_progress()) return;

    if (wakeup_pending) {
        wakeup_pending = false;
        nuphy_rf_prepare_wakeup();
    }
    if (pending_link.pending) {
        pending_link.pending = false;
        if (pending_link.mode == dev_info.link_mode) {
            uart_send_cmd(CMD_SET_LINK, pending_link.ack_count, pending_link.delay_ms);
        }
    }
    if (dfu_pending) {
        dfu_pending = false;
        if (dev_info.link_mode == LINK_USB) nuphy_rf_enter_dfu();
    }
    rf_uart_receive(false);
}

void nuphy_rf_enter_dfu(void) {
    if (nuphy_rf_reset_in_progress()) {
        dfu_pending = true;
        return;
    }
    uart_send_cmd(CMD_RF_DFU, 10, 20);
}

void nuphy_rf_set_link(uint8_t mode, uint8_t ack_count, uint8_t delay_ms) {
    nuphy_wireless_set_active_link(mode);
    if (nuphy_rf_reset_in_progress()) {
        pending_link.pending   = true;
        pending_link.mode      = dev_info.link_mode;
        pending_link.ack_count = ack_count;
        pending_link.delay_ms  = delay_ms;
        return;
    }
    uart_send_cmd(CMD_SET_LINK, ack_count, delay_ms);
}

bool nuphy_rf_request_new_adv(uint8_t retries) {
    while (retries--) {
        uart_send_cmd(CMD_NEW_ADV, 0, 1);
        wait_ms(20);
        uart_receive_pro();
        if (f_rf_new_adv_ok) {
            return true;
        }
    }

    return false;
}

void nuphy_rf_factory_reset(void) {
    uart_send_cmd(CMD_SET_LINK, 10, 10);
    uart_send_cmd(CMD_CLR_DEVICE, 10, 10);
}

void nuphy_rf_prepare_wakeup(void) {
    if (dev_info.link_mode == LINK_USB) {
        return;
    }

    dev_info.rf_state = RF_IDLE;
    if (nuphy_rf_reset_in_progress()) {
        wakeup_pending = true;
        return;
    }
    uart_send_cmd(CMD_HAND, 0, 1);
}

void nuphy_rf_request_sleep(bool keep_connection) {
    uart_send_cmd(keep_connection ? CMD_SET_CONFIG : CMD_SLEEP, 5, 5);
    // The caller reconfigures the wake pin next.
    uart_tx_settle();
}

bool nuphy_wireless_link_show_time_elapsed(void) {
    return rf_link_show_time >= RF_LINK_SHOW_TIME;
}

void nuphy_wireless_reset_link_show_time(void) {
    rf_link_show_time = 0;
}
