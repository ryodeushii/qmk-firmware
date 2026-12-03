/*
Copyright 2024 @ jincao1, inspired by Keychron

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

#include "rf_queue.h"

#include <string.h>

#include "rf_protocol.h"
#include "timer.h"

// 63 usable entries; leave one slot empty to distinguish full from empty.
#define RF_QUEUE_SIZE    64
#define RF_QUEUE_PACE_MS 25

typedef struct {
    uint8_t cmd;
    uint8_t length;
    uint8_t payload[16];
} rf_report_t;

typedef struct {
    rf_report_t report;
    uint8_t     repeats;
} rf_keyboard_repair_t;

static rf_report_t queue[RF_QUEUE_SIZE];
static uint8_t     queue_head;
static uint8_t     queue_tail;
static uint32_t    dequeue_timer;
static uint32_t    repeat_timer;
static uint32_t    queued_repeat_timer;

static rf_keyboard_repair_t  byte_repair;
static rf_keyboard_repair_t  bit_repair;
static rf_keyboard_repair_t *queued_repair;

static const struct {
    uint8_t cmd;
    uint8_t length;
} release_reports[] = {
    {CMD_RPT_BYTE_KB, 8}, {CMD_RPT_BIT_KB, 16}, {CMD_RPT_MS, 5}, {CMD_RPT_CONSUME, 2}, {CMD_RPT_SYS, 2},
};
static uint8_t releases_remaining;

static uint8_t queue_next(uint8_t index) {
    return (index + 1) % RF_QUEUE_SIZE;
}

void clear_report_buffer(void) {
    byte_repair.report.cmd = CMD_NULL;
    bit_repair.report.cmd  = CMD_NULL;
    queued_repair          = NULL;
}

void clear_report_buffer_and_queue(void) {
    clear_report_buffer();
    queue_tail = queue_head;
    // An inactivity/STOP clear may discard queued edges, not releases owed to the host.
}

void rf_reports_delay_repair(void) {
    repeat_timer = timer_read32();
}

static void send_report(uint8_t cmd, const uint8_t *payload, uint8_t length) {
    uart_send_report(cmd, payload, length);
    rf_reports_delay_repair();
}

static rf_keyboard_repair_t *send_new_report(uint8_t cmd, const uint8_t *payload, uint8_t length, uint8_t repeats) {
    send_report(cmd, payload, length);

    rf_keyboard_repair_t *repair;
    if (cmd == CMD_RPT_BYTE_KB) {
        repair = &byte_repair;
    } else if (cmd == CMD_RPT_BIT_KB) {
        repair = &bit_repair;
    } else {
        return NULL;
    }

    repair->report.cmd    = cmd;
    repair->report.length = length;
    memcpy(repair->report.payload, payload, length);
    // Refresh the initial repair cadence for both parts of the keyboard state.
    byte_repair.repeats = repeats;
    bit_repair.repeats  = repeats;
    return repair;
}

static void repeat_report(rf_keyboard_repair_t *repair) {
    send_report(repair->report.cmd, repair->report.payload, repair->report.length);
    if (repair->repeats < 11) ++repair->repeats;
}

static uint8_t get_repeat_interval(void) {
    const uint8_t repeats = byte_repair.repeats > bit_repair.repeats ? byte_repair.repeats : bit_repair.repeats;
    if (repeats == 0) return 50;
    if (repeats <= 4) return 8;
    if (repeats <= 7) return 12;
    if (repeats <= 10) return 14;
    return 25;
}

bool rf_reports_submit(bool ready, uint8_t cmd, const uint8_t *payload, uint8_t length) {
    if (ready && queue_head == queue_tail && !releases_remaining) {
        send_new_report(cmd, payload, length, 1);
        return true;
    }

    const uint8_t next = queue_next(queue_head);
    if (next == queue_tail) {
        // Never replay an incomplete press/release stream. If recovery is already
        // sending releases, none of this new backlog has reached the receiver.
        clear_report_buffer_and_queue();
        if (!releases_remaining) releases_remaining = sizeof(release_reports) / sizeof(release_reports[0]);
        return false;
    }

    queue[queue_head].cmd    = cmd;
    queue[queue_head].length = length;
    memcpy(queue[queue_head].payload, payload, length);
    queue_head = next;
    return true;
}

void rf_reports_task(uint32_t inactivity) {
    if (releases_remaining || queue_head != queue_tail) {
        const uint32_t now = timer_read32();
        if (now - dequeue_timer > RF_QUEUE_PACE_MS) {
            dequeue_timer = now;
            if (releases_remaining) {
                static const uint8_t all_up[16] = {0};
                const uint8_t index = sizeof(release_reports) / sizeof(release_reports[0]) - releases_remaining;
                send_new_report(release_reports[index].cmd, all_up, release_reports[index].length, 0);
                --releases_remaining;
            } else {
                const rf_report_t *report = &queue[queue_tail];
                queued_repair = send_new_report(report->cmd, report->payload, report->length, 0);
                queued_repeat_timer = repeat_timer;
                queue_tail = queue_next(queue_tail);
                if (queue_tail == queue_head) queued_repair = NULL;
            }
        } else if (queued_repair && now - queued_repeat_timer > 3) {
            send_report(queued_repair->report.cmd, queued_repair->report.payload, queued_repair->report.length);
            queued_repeat_timer = repeat_timer;
        }
        return;
    }

    if ((byte_repair.report.cmd || bit_repair.report.cmd) && timer_elapsed32(repeat_timer) >= get_repeat_interval()) {
        if (inactivity <= 25) { // Inactivity increments every 10 ms.
            if (byte_repair.report.cmd) repeat_report(&byte_repair);
            if (bit_repair.report.cmd) repeat_report(&bit_repair);
        } else {
            clear_report_buffer();
        }
    }
}
