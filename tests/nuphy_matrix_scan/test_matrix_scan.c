// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include <assert.h>

#include "matrix.h"

void matrix_init_custom(void);
uint8_t matrix_scan_custom(matrix_row_t current_matrix[]);

#define BIT(n) (1u << (n))
#define LAST_COL BIT(MATRIX_COLS - 1) // B3 on all four scanners

static enum { ALL_HIGH, EARLY_GLITCH, STUCK_LOW, INTERRUPTED } idle_signal;
static uint16_t pressed[MATRIX_ROWS][4];
static matrix_row_t raw[MATRIX_ROWS];
static unsigned row, idle_polls, ports_seen;
static bool selected, delayed;

uint16_t palReadPort(unsigned port) {
    if (!selected) {
        if (ports_seen == 0) {
            // Fail deterministically if the scanner never leaves its guard.
            assert(++idle_polls <= 170);
        }
        ports_seen |= BIT(port);
        if (ports_seen == (MATRIX_COLS == 21 ? 0xFu : 0x3u)) {
            ports_seen = 0;
        }
    } else {
        assert(delayed);
    }

    uint16_t low = selected ? pressed[row][port] : 0;
    if (idle_signal == STUCK_LOW && port == GPIOB) {
        low |= BIT(3);
    }
    if (idle_signal == STUCK_LOW && port == GPIOD) {
        low |= BIT(2);
    }
    if (!selected && idle_signal == STUCK_LOW && row == 0 && idle_polls % 3 == 0 && port == GPIOA) {
        low |= BIT(6); // Unsettled only on this row, despite a high final poll.
    }
    if (!selected && idle_signal == EARLY_GLITCH && idle_polls == 6 && port == GPIOA) {
        low |= BIT(5);
    }
    if (!selected && idle_signal == INTERRUPTED && idle_polls % 10 == 0 && port == GPIOB) {
        low |= BIT(3);
    }
    return (uint16_t)~low;
}

static unsigned row_port(void) {
    return row < 2 ? GPIOC : GPIOA;
}

static unsigned row_pin(void) {
    return BIT(row < 2 ? row + 14 : row - 2);
}

void palClearPort(unsigned port, unsigned mask) {
    assert(!selected && row < MATRIX_ROWS && port == row_port() && mask == row_pin());
    assert(ports_seen == 0);
    if (idle_signal == ALL_HIGH) {
        assert(idle_polls == 10);
    } else if (idle_signal == EARLY_GLITCH) {
        // Five good samples, one glitch, then exactly ten good samples.
        assert(idle_polls == 16);
    }
    selected = true;
}

void matrix_output_select_delay(void) {
    assert(selected && !delayed);
    delayed = true;
}

void palSetPort(unsigned port, unsigned mask) {
    if (selected && port == row_port() && (mask & row_pin())) {
        selected = delayed = false;
        idle_polls = 0;
        ++row;
    }
}

void palSetGroupMode(unsigned port, unsigned mask, unsigned offset, unsigned mode) {
    (void)port;
    (void)mask;
    (void)offset;
    (void)mode;
}

static bool scan(void) {
    row = 0;
    const bool changed = matrix_scan_custom(raw);
    assert(row == MATRIX_ROWS && !selected);
    return changed;
}

static void test_fast_repeats(void) {
    for (unsigned i = 0; i < 16; ++i) {
        idle_signal = i < 8 ? ALL_HIGH : EARLY_GLITCH;
        pressed[2][GPIOB] = (i % 2 == 0) ? BIT(3) : 0;
        assert(scan());
        assert(raw[2] == (i % 2 == 0 ? LAST_COL : 0));
        for (unsigned other = 0; other < MATRIX_ROWS; ++other) {
            if (other != 2) {
                assert(raw[other] == 0);
            }
        }
    }
    assert(!scan());
}

static void test_faults_and_recovery(void) {
    // Establish a valid press before the fault; other rows are released.
    pressed[0][GPIOB] = BIT(3);
    assert(scan() && raw[0] == LAST_COL);
    pressed[0][GPIOB] = 0;

    idle_signal = STUCK_LOW;
    pressed[0][GPIOA] = BIT(4) | BIT(6);
    pressed[3][GPIOA] = BIT(6);
    pressed[4][GPIOC] = BIT(10); // Halo96 has an additional valid column here.
    assert(scan());
    assert(raw[0] == (LAST_COL | BIT(0)));
    assert(raw[1] == 0 && raw[2] == 0 && raw[5] == 0);
    assert(raw[3] == BIT(2)); // A6 is valid when scanning this row.
    assert(raw[4] == (MATRIX_COLS == 21 ? BIT(16) : 0));
    assert(!scan());

    // No ten consecutive highs, even though B3 is high in the selected sample.
    idle_signal = INTERRUPTED;
    pressed[0][GPIOA] = BIT(4);
    assert(!scan());
    assert(raw[0] == (LAST_COL | BIT(0)) && raw[1] == 0);

    idle_signal = EARLY_GLITCH;
    pressed[1][GPIOB] = BIT(3);
    assert(scan());
    assert(raw[0] == BIT(0) && raw[1] == LAST_COL);
    assert(!scan());
}

int main(void) {
    matrix_init_custom();
    test_fast_repeats();
    test_faults_and_recovery();
}
