// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <vector>

#include "test_common.hpp"

extern "C" {
#include "keyboards/nuphy/common/wireless/rf_protocol.h"
#include "keyboards/nuphy/common/wireless/rf_frame.h"
#include "keyboards/nuphy/common/wireless/rf_queue.h"
#include "keyboards/nuphy/common/wireless/rf_reset.h"
void set_time(uint32_t t);
}

namespace {
struct Packet {
    uint8_t              cmd;
    std::vector<uint8_t> payload;

    bool operator==(const Packet& other) const { return cmd == other.cmd && payload == other.payload; }
};

std::vector<Packet> packets;

class NuphyRfReports : public ::testing::Test {
protected:
    void SetUp() override {
        clear_report_buffer_and_queue();
        // Keep time monotonic across tests: periodic deadlines persist across clears.
        static uint32_t time_base = 1000;
        now                        = time_base;
        time_base += 1000;
        set_time(now);
        packets.clear();
    }

    void step(uint32_t elapsed, uint32_t inactivity = 0) {
        now += elapsed;
        set_time(now);
        rf_reports_task(inactivity);
    }

private:
    uint32_t now;
};
} // namespace

extern "C" void uart_send_report(uint8_t cmd, const uint8_t* data, uint8_t length) {
    packets.push_back({cmd, {data, data + length}});
}

TEST_F(NuphyRfReports, FirstDequeueAndOneShotReportsDoNotReplay) {
    const uint8_t mouse[] = {1, 2, 3, 4, 5};
    const uint8_t press[] = {0xe9, 0};
    const uint8_t off[]   = {0, 0};
    ASSERT_TRUE(rf_reports_submit(false, CMD_RPT_MS, mouse, sizeof(mouse)));
    ASSERT_TRUE(rf_reports_submit(false, CMD_RPT_CONSUME, press, sizeof(press)));
    ASSERT_TRUE(rf_reports_submit(true, CMD_RPT_CONSUME, off, sizeof(off)));
    step(0);
    step(25);
    ASSERT_EQ(packets.size(), 1u);
    step(1);
    step(4);
    ASSERT_EQ(packets.size(), 2u);
    step(22);
    ASSERT_EQ(packets.size(), 3u);

    ASSERT_TRUE(rf_reports_submit(false, CMD_RPT_SYS, press, sizeof(press)));
    ASSERT_TRUE(rf_reports_submit(true, CMD_RPT_SYS, off, sizeof(off)));
    step(25); // The next burst has no dequeued packet to repeat.
    ASSERT_EQ(packets.size(), 3u);
    step(1);
    step(26);
    step(100);
    EXPECT_EQ(packets, (std::vector<Packet>{{CMD_RPT_MS, {1, 2, 3, 4, 5}},
                                          {CMD_RPT_CONSUME, {0xe9, 0}},
                                          {CMD_RPT_CONSUME, {0, 0}},
                                          {CMD_RPT_SYS, {0xe9, 0}},
                                          {CMD_RPT_SYS, {0, 0}}}));
}

TEST_F(NuphyRfReports, QueuedKeyboardPressRepairAndReleaseStayInOrder) {
    const uint8_t press[8]   = {0, 0, 4};
    const uint8_t release[8] = {0};
    ASSERT_TRUE(rf_reports_submit(false, CMD_RPT_BYTE_KB, press, sizeof(press)));
    ASSERT_TRUE(rf_reports_submit(true, CMD_RPT_BYTE_KB, release, sizeof(release)));
    step(0);
    step(3);
    ASSERT_EQ(packets.size(), 1u);
    step(1);
    step(22);
    step(49);
    ASSERT_EQ(packets.size(), 3u);
    step(1);
    const Packet down = {CMD_RPT_BYTE_KB, {0, 0, 4, 0, 0, 0, 0, 0}};
    const Packet up   = {CMD_RPT_BYTE_KB, std::vector<uint8_t>(8)};
    EXPECT_EQ(packets, (std::vector<Packet>{down, down, up, up}));
}

TEST_F(NuphyRfReports, BothKeyboardBanksSurviveAnInterleavedOneShot) {
    const uint8_t byte[8] = {2, 0, 4};
    const uint8_t bit[16] = {0, 0, 1};
    const uint8_t usage[] = {1, 0};
    ASSERT_TRUE(rf_reports_submit(true, CMD_RPT_BYTE_KB, byte, sizeof(byte)));
    ASSERT_TRUE(rf_reports_submit(true, CMD_RPT_BIT_KB, bit, sizeof(bit)));
    ASSERT_TRUE(rf_reports_submit(false, CMD_RPT_SYS, usage, sizeof(usage)));
    step(0);
    step(8);
    ASSERT_EQ(packets.size(), 5u);
    EXPECT_EQ(packets[3], packets[0]);
    EXPECT_EQ(packets[4], packets[1]);
}

TEST_F(NuphyRfReports, OverflowDiscardsBacklogAndReleasesBeforeNewInput) {
    const uint8_t press[8] = {0, 0, 4};
    const uint8_t mouse[]  = {1, 0, 0, 0, 0};
    ASSERT_TRUE(rf_reports_submit(true, CMD_RPT_BYTE_KB, press, sizeof(press)));
    for (unsigned i = 0; i < 63; ++i) {
        ASSERT_TRUE(rf_reports_submit(false, CMD_RPT_MS, mouse, sizeof(mouse)));
    }
    ASSERT_FALSE(rf_reports_submit(false, CMD_RPT_MS, mouse, sizeof(mouse)));
    const uint8_t fresh[] = {2, 0, 0, 0, 0};
    ASSERT_TRUE(rf_reports_submit(true, CMD_RPT_MS, fresh, sizeof(fresh)));
    for (unsigned i = 0; i < 6; ++i) {
        step(26, 1000);
    }
    EXPECT_EQ(packets, (std::vector<Packet>{{CMD_RPT_BYTE_KB, {0, 0, 4, 0, 0, 0, 0, 0}},
                                          {CMD_RPT_BYTE_KB, std::vector<uint8_t>(8)},
                                          {CMD_RPT_BIT_KB, std::vector<uint8_t>(16)},
                                          {CMD_RPT_MS, std::vector<uint8_t>(5)},
                                          {CMD_RPT_CONSUME, {0, 0}},
                                          {CMD_RPT_SYS, {0, 0}},
                                          {CMD_RPT_MS, {2, 0, 0, 0, 0}}}));
}

TEST_F(NuphyRfReports, DisconnectClearCannotCancelOverflowRecovery) {
    const uint8_t mouse[] = {1, 0, 0, 0, 0};
    for (unsigned i = 0; i < 63; ++i) {
        ASSERT_TRUE(rf_reports_submit(false, CMD_RPT_MS, mouse, sizeof(mouse)));
    }
    ASSERT_FALSE(rf_reports_submit(false, CMD_RPT_MS, mouse, sizeof(mouse)));
    step(26);
    ASSERT_EQ(packets.size(), 1u);

    ASSERT_TRUE(rf_reports_submit(false, CMD_RPT_MS, mouse, sizeof(mouse)));
    clear_report_buffer_and_queue();
    for (unsigned i = 0; i < 5; ++i) {
        step(26, 1000);
    }
    EXPECT_EQ(packets, (std::vector<Packet>{{CMD_RPT_BYTE_KB, std::vector<uint8_t>(8)},
                                          {CMD_RPT_BIT_KB, std::vector<uint8_t>(16)},
                                          {CMD_RPT_MS, std::vector<uint8_t>(5)},
                                          {CMD_RPT_CONSUME, {0, 0}},
                                          {CMD_RPT_SYS, {0, 0}}}));
}

TEST(NuphyRfReset, NeverSkipsPinPhasesAfterLatePoll) {
    EXPECT_EQ(rf_reset_next_phase(RF_RESET_PRE_DELAY, 99), RF_RESET_PRE_DELAY);
    EXPECT_EQ(rf_reset_next_phase(RF_RESET_PRE_DELAY, 1000), RF_RESET_HELD_LOW);
    EXPECT_EQ(rf_reset_next_phase(RF_RESET_HELD_LOW, 49), RF_RESET_HELD_LOW);
    EXPECT_EQ(rf_reset_next_phase(RF_RESET_HELD_LOW, 1000), RF_RESET_SETTLING);
    EXPECT_EQ(rf_reset_next_phase(RF_RESET_SETTLING, 49), RF_RESET_SETTLING);
    EXPECT_EQ(rf_reset_next_phase(RF_RESET_SETTLING, 50), RF_RESET_IDLE);
}

namespace {
// A status frame: link mode, rf state, led, charge, battery.
const uint8_t status_frame[] = {UART_HEAD, CMD_RF_STS_SYSC, 0x01, 5, 1, 2, 3, 0, 80, 1 + 2 + 3 + 0 + 80};

struct RxBuffer {
    uint8_t bytes[UART_MAX_LEN] = {};

    RxBuffer(const uint8_t* frame, uint8_t length) { std::copy(frame, frame + length, bytes); }

    uint8_t check(uint8_t rx_len, uint8_t* payload_len, uint8_t* frame_len = nullptr) const {
        uint8_t unused;
        return rf_frame_check(bytes, rx_len, frame_len ? frame_len : &unused, payload_len);
    }
};
} // namespace

TEST(NuphyRfFrame, AcceptsDataFrameAndReportsWhereItEnds) {
    RxBuffer buf(status_frame, sizeof(status_frame));
    uint8_t  payload_len = 0xff;
    uint8_t  frame_len   = 0xff;
    EXPECT_EQ(buf.check(sizeof(status_frame), &payload_len, &frame_len), RX_Done);
    EXPECT_EQ(payload_len, 5);
    EXPECT_EQ(frame_len, sizeof(status_frame));

    // One receive batch can hold the start of the next frame.
    buf.bytes[sizeof(status_frame)]     = UART_HEAD;
    buf.bytes[sizeof(status_frame) + 1] = CMD_HAND;
    payload_len                         = 0xff;
    frame_len                           = 0xff;
    EXPECT_EQ(buf.check(sizeof(status_frame) + 2, &payload_len, &frame_len), RX_Done);
    EXPECT_EQ(payload_len, 5);
    EXPECT_EQ(frame_len, sizeof(status_frame));
}

TEST(NuphyRfFrame, AckFollowedByDataFrameYieldsBothFrames) {
    // The ACK of a report and a status reply in one receive batch.
    uint8_t batch[3 + sizeof(status_frame)] = {UART_HEAD, CMD_SET_LINK, 0xA0};
    std::copy(status_frame, status_frame + sizeof(status_frame), batch + 3);

    uint8_t payload_len = 0xff;
    uint8_t frame_len   = 0xff;
    ASSERT_EQ(rf_frame_check(batch, sizeof(batch), &frame_len, &payload_len), RX_Done);
    EXPECT_EQ(frame_len, 3);
    EXPECT_EQ(payload_len, 0);
    EXPECT_TRUE(rf_frame_is_ack(batch, frame_len));

    ASSERT_EQ(rf_frame_check(batch + 3, sizeof(batch) - 3, &frame_len, &payload_len), RX_Done);
    EXPECT_EQ(frame_len, sizeof(status_frame));
    EXPECT_EQ(payload_len, 5);
    EXPECT_FALSE(rf_frame_is_ack(batch + 3, frame_len));
}

TEST(NuphyRfFrame, DataFrameFollowedByAckYieldsBothFrames) {
    uint8_t batch[sizeof(status_frame) + 3];
    std::copy(status_frame, status_frame + sizeof(status_frame), batch);
    const uint8_t ack[] = {UART_HEAD, CMD_SET_LINK, 0xA0};
    std::copy(ack, ack + sizeof(ack), batch + sizeof(status_frame));

    uint8_t payload_len = 0xff;
    uint8_t frame_len   = 0xff;
    ASSERT_EQ(rf_frame_check(batch, sizeof(batch), &frame_len, &payload_len), RX_Done);
    ASSERT_EQ(frame_len, sizeof(status_frame));

    ASSERT_EQ(rf_frame_check(batch + frame_len, sizeof(batch) - frame_len, &frame_len, &payload_len), RX_Done);
    EXPECT_EQ(frame_len, 3);
    EXPECT_TRUE(rf_frame_is_ack(batch + sizeof(status_frame), frame_len));
}

TEST(NuphyRfFrame, AckFollowedByTruncatedFrameKeepsTheAck) {
    const uint8_t batch[] = {UART_HEAD, CMD_SET_LINK, 0xA0, UART_HEAD, CMD_RF_STS_SYSC, 0x01, 5, 1, 2};

    uint8_t payload_len = 0xff;
    uint8_t frame_len   = 0xff;
    ASSERT_EQ(rf_frame_check(batch, sizeof(batch), &frame_len, &payload_len), RX_Done);
    EXPECT_EQ(frame_len, 3);
    EXPECT_EQ(rf_frame_check(batch + 3, sizeof(batch) - 3, &frame_len, &payload_len), RX_DATA_ERR);
}

TEST(NuphyRfFrame, RejectsTruncatedFrameEvenWhenStaleBytesMatchChecksum) {
    // An earlier frame left its payload and checksum in the buffer.
    RxBuffer buf(status_frame, sizeof(status_frame));
    // The new frame declares the same length and payload start, but stops early.
    const uint8_t truncated[] = {UART_HEAD, CMD_RF_STS_SYSC, 0x01, 5, 1, 2};
    std::copy(truncated, truncated + sizeof(truncated), buf.bytes);

    uint8_t payload_len = 0xff;
    EXPECT_EQ(buf.check(sizeof(truncated), &payload_len), RX_DATA_ERR);
    EXPECT_EQ(payload_len, 0);
    // Checksum byte missing.
    EXPECT_EQ(buf.check(sizeof(status_frame) - 1, &payload_len), RX_DATA_ERR);
}

TEST(NuphyRfFrame, RejectsWrongChecksum) {
    RxBuffer buf(status_frame, sizeof(status_frame));
    buf.bytes[sizeof(status_frame) - 1] ^= 1;
    uint8_t payload_len = 0xff;
    EXPECT_EQ(buf.check(sizeof(status_frame), &payload_len), RX_SUM_ERR);
    EXPECT_EQ(payload_len, 0);
}

TEST(NuphyRfFrame, AcceptsThreeByteAckWithoutReadingStaleLength) {
    // A stale oversize length byte from an earlier batch must not reject the ACK.
    const uint8_t stale[] = {UART_HEAD, CMD_SET_LINK, 0xA0, UART_HEAD};
    RxBuffer      buf(stale, sizeof(stale));

    uint8_t payload_len = 0xff;
    EXPECT_EQ(buf.check(3, &payload_len), RX_Done);
    EXPECT_EQ(payload_len, 0);
    EXPECT_TRUE(rf_frame_is_ack(buf.bytes, 3));

    buf.bytes[2] = 0x00;
    EXPECT_EQ(buf.check(3, &payload_len), RX_Done);
    EXPECT_FALSE(rf_frame_is_ack(buf.bytes, 3));

    // A data frame is never an ACK, whatever its third byte.
    RxBuffer data(status_frame, sizeof(status_frame));
    data.bytes[2] = 0xA0;
    EXPECT_FALSE(rf_frame_is_ack(data.bytes, sizeof(status_frame)));

    // A lone head byte has no command.
    EXPECT_EQ(buf.check(1, &payload_len), RX_DATA_ERR);
}

TEST(NuphyRfFrame, RejectsOversizeLength) {
    RxBuffer buf(status_frame, sizeof(status_frame));
    buf.bytes[3]        = UART_MAX_LEN - 4;
    uint8_t payload_len = 0xff;
    EXPECT_EQ(buf.check(UART_MAX_LEN, &payload_len), RX_DATA_ERR);
    EXPECT_EQ(buf.check(4, &payload_len), RX_DATA_ERR);
    EXPECT_EQ(payload_len, 0);

    // The largest length that fits the buffer is still accepted.
    buf.bytes[3] = UART_MAX_LEN - 5;
    for (uint8_t i = 4; i < UART_MAX_LEN - 1; i++)
        buf.bytes[i] = 1;
    buf.bytes[UART_MAX_LEN - 1] = UART_MAX_LEN - 5;
    EXPECT_EQ(buf.check(UART_MAX_LEN, &payload_len), RX_Done);
    EXPECT_EQ(payload_len, UART_MAX_LEN - 5);
}
