/*
 * Eager key-down with a per-key press lockout. Track stable release from the
 * first observed up sample, but report key-up only after both windows expire.
 */

#include "quantum/debounce.h"
#include "debounce.h"
#include "../config/config.h"
#include "timer.h"
#include <string.h>

typedef struct {
    uint8_t press_remaining;
    uint8_t release_remaining;
} debounce_counter_t;

static debounce_counter_t debounce_counters[MATRIX_ROWS][MATRIX_COLS];
static matrix_row_t       previous_raw[MATRIX_ROWS];
static matrix_row_t       active_keys[MATRIX_ROWS];
static fast_timer_t       last_time;
static bool               timers_active;

void debounce_init(void) {
    memset(debounce_counters, 0, sizeof(debounce_counters));
    memset(previous_raw, 0, sizeof(previous_raw));
    memset(active_keys, 0, sizeof(active_keys));
    timers_active = false;
}

static inline uint8_t count_down(uint8_t remaining, fast_timer_t elapsed) {
    return elapsed < remaining ? remaining - elapsed : 0;
}

bool debounce(matrix_row_t raw[], matrix_row_t cooked[], bool changed) {
    if (!changed && !timers_active) {
        return false;
    }

    const fast_timer_t now     = timer_read_fast();
    const fast_timer_t elapsed = TIMER_DIFF_FAST(now, last_time);
    last_time                  = now;
    if (!changed && elapsed == 0) {
        return false;
    }

    bool cooked_changed = false;
    timers_active       = false;

    for (uint8_t row = 0; row < MATRIX_ROWS; ++row) {
        const matrix_row_t raw_row     = raw[row];
        const matrix_row_t raw_changes = raw_row ^ previous_raw[row];
        matrix_row_t       work        = raw_changes | active_keys[row];
        if (!work) {
            continue;
        }

        matrix_row_t cooked_row = cooked[row];
        matrix_row_t pending    = 0;
        for (uint8_t col = 0; work && col < MATRIX_COLS; ++col, work >>= 1) {
            if (!(work & 1u)) {
                continue;
            }

            const matrix_row_t  mask    = MATRIX_ROW_SHIFTER << col;
            debounce_counter_t *counter = &debounce_counters[row][col];
            counter->press_remaining    = count_down(counter->press_remaining, elapsed);

            if (raw_row & mask) {
                counter->release_remaining = 0;
                if (!(cooked_row & mask)) {
                    cooked_row |= mask;
                    counter->press_remaining = keyboard_config.common.debounce_press_ms;
                }
            } else {
                // A new up sample starts a fresh window, even during press lockout.
                if (raw_changes & mask) {
                    counter->release_remaining = keyboard_config.common.debounce_release_ms;
                } else {
                    counter->release_remaining = count_down(counter->release_remaining, elapsed);
                }
                if (!counter->press_remaining && !counter->release_remaining) {
                    cooked_row &= ~mask;
                }
            }

            if (counter->press_remaining || counter->release_remaining) {
                pending |= mask;
            }
        }

        if (cooked[row] != cooked_row) {
            cooked[row]    = cooked_row;
            cooked_changed = true;
        }
        previous_raw[row] = raw_row;
        active_keys[row]  = pending;
        timers_active |= pending != 0;
    }

    return cooked_changed;
}

void adjust_debounce(uint8_t dir, DEBOUNCE_EVENT debounce_event) {
#if DEBOUNCE > 0
    if (dir) {
        if (debounce_event == DEBOUNCE_PRESS && keyboard_config.common.debounce_press_ms < 99) {
            keyboard_config.common.debounce_press_ms += DEBOUNCE_STEP;
        } else if (debounce_event == DEBOUNCE_RELEASE && keyboard_config.common.debounce_release_ms < 99) {
            keyboard_config.common.debounce_release_ms += DEBOUNCE_STEP;
        }
    } else if (!dir) {
        if (debounce_event == DEBOUNCE_PRESS && keyboard_config.common.debounce_press_ms > 0) {
            keyboard_config.common.debounce_press_ms -= DEBOUNCE_STEP;
        } else if (debounce_event == DEBOUNCE_RELEASE && keyboard_config.common.debounce_release_ms > 0) {
            keyboard_config.common.debounce_release_ms -= DEBOUNCE_STEP;
        }
    }
    save_config_to_eeprom();
#endif
}
