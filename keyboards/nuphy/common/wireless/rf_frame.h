// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

#include "rf_protocol.h"

#define RF_FRAME_ACK 0xA0

// A head byte can never be a length byte, so a head byte in the length
// position always starts the next frame.
static_assert(UART_HEAD >= UART_MAX_LEN - 4, "UART_HEAD must not be a valid payload length");

// Frames from the RF module: 5A cmd ack len payload[len] sum, where sum is the
// byte sum of the payload. ACK-only replies are 3 bytes long (5A cmd A0) and
// carry no length byte.
//
// Checks the frame at the start of buf, where rx_len bytes of one receive
// batch are left. A batch may hold more than one frame: an ACK is often
// followed directly by a status reply. Bytes past rx_len are left over from an
// earlier batch and are never read.
//
// Returns RX_Done and sets *frame_len to the bytes the frame occupies and
// *payload_len to the number of checked payload bytes at buf[4], or returns
// RX_DATA_ERR or RX_SUM_ERR.
static inline uint8_t rf_frame_check(const uint8_t *buf, uint8_t rx_len, uint8_t *frame_len, uint8_t *payload_len) {
    *frame_len   = 0;
    *payload_len = 0;

    if (rx_len < 2) return RX_DATA_ERR; // no command byte
    if (rx_len < 4) {                   // ACK shape, no length byte
        *frame_len = rx_len;
        return RX_Done;
    }
    if (buf[3] == UART_HEAD) { // ACK shape, followed by the next frame
        *frame_len = 3;
        return RX_Done;
    }

    uint8_t len = buf[3];
    if (len >= UART_MAX_LEN - 4) return RX_DATA_ERR;
    if (rx_len == 4) { // header without payload or checksum: accepted as before
        *frame_len = 4;
        return RX_Done;
    }
    if (rx_len < 5 + len) return RX_DATA_ERR;

    uint8_t sum = 0;
    for (uint8_t i = 0; i < len; i++) {
        sum += buf[4 + i];
    }
    if (sum != buf[4 + len]) return RX_SUM_ERR;

    *frame_len   = 5 + len;
    *payload_len = len;
    return RX_Done;
}

static inline bool rf_frame_is_ack(const uint8_t *buf, uint8_t frame_len) {
    return frame_len == 3 && buf[2] == RF_FRAME_ACK;
}
