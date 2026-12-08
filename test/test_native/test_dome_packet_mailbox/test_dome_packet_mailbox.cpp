// =============================================================================
// test/test_native/test_dome_packet_mailbox/test_dome_packet_mailbox.cpp
//
// Native tests for the dome packet mailbox (#577): latest wins, staleness at
// 100 ms, no torn read, and the one-shot wake request the SyRen backend (#572)
// raises, with nothing but stops before its byte (#598).
// =============================================================================
#include <unity.h>

#include "dome_packet_mailbox.h"

void setUp() {}
void tearDown() {}

namespace {

DomePacketTick takeAt(const DomePacketMailbox& mailbox, DomePacketReader& reader, uint32_t nowMs) {
    return domePacketMailboxTake(mailbox, domePacketMailboxLoad(mailbox), reader, nowMs);
}

}  // namespace

// Nothing published: no dome packet, so the Sabertooth sends the feet only.
void test_empty_slot_sends_no_dome_packet() {
    DomePacketMailbox mailbox;
    DomePacketReader reader = {};
    const DomePacketTick tick = takeAt(mailbox, reader, 5000);
    TEST_ASSERT_FALSE(tick.sendDome);
    TEST_ASSERT_FALSE(tick.sendWake);
}

// One slot: the second put overwrites the first.
void test_latest_put_wins() {
    DomePacketMailbox mailbox;
    DomePacketReader reader = {};
    domePacketMailboxPut(mailbox, 40, 1000);
    domePacketMailboxPut(mailbox, -90, 1010);
    const DomePacketTick tick = takeAt(mailbox, reader, 1020);
    TEST_ASSERT_TRUE(tick.sendDome);
    TEST_ASSERT_EQUAL_INT16(-90, tick.power);
}

// Fresh through 100 ms of age, a stop from 101 ms, carried again after a put.
void test_stale_after_100ms_sends_a_stop() {
    DomePacketMailbox mailbox;
    DomePacketReader reader = {};
    domePacketMailboxPut(mailbox, 60, 3000);

    DomePacketTick tick = takeAt(mailbox, reader, 3100);
    TEST_ASSERT_TRUE(tick.sendDome);
    TEST_ASSERT_EQUAL_INT16(60, tick.power);

    tick = takeAt(mailbox, reader, 3101);
    TEST_ASSERT_TRUE(tick.sendDome);
    TEST_ASSERT_EQUAL_INT16(0, tick.power);

    domePacketMailboxPut(mailbox, 60, 3120);
    tick = takeAt(mailbox, reader, 3120);
    TEST_ASSERT_EQUAL_INT16(60, tick.power);
}

// The 16-bit age reads small again 65.536 s after a put. A word the reader once
// judged stale stays a stop until it changes.
void test_stale_word_does_not_alias_fresh_after_16_bit_wrap() {
    DomePacketMailbox mailbox;
    DomePacketReader reader = {};
    domePacketMailboxPut(mailbox, 100, 10000);
    for (uint32_t now = 10000; now <= 10000 + 65536 + 200; now += 20) {
        const DomePacketTick tick = takeAt(mailbox, reader, now);
        TEST_ASSERT_TRUE(tick.sendDome);
        if (now - 10000 > kDomePacketStaleMs) {
            TEST_ASSERT_EQUAL_INT16(0, tick.power);
        }
    }
}

// A put landing between the reader's load and its clock read carries a stamp
// newer than nowMs: fresh, not ~65 s old.
void test_stamp_just_ahead_of_now_is_fresh() {
    DomePacketMailbox mailbox;
    DomePacketReader reader = {};
    domePacketMailboxPut(mailbox, -20, 70002);
    const DomePacketTick tick = takeAt(mailbox, reader, 70000);
    TEST_ASSERT_TRUE(tick.sendDome);
    TEST_ASSERT_EQUAL_INT16(-20, tick.power);
}

// No torn read: power and stamp share one word, so every load returns a whole
// put. Both ends of the scale, a stop, and a clamp, each paired with a stamp
// whose low half has its top bit set (sign extension would corrupt the power).
void test_one_word_carries_power_and_stamp_whole() {
    const int16_t powers[] = {127, -127, 0, 1, -1};
    for (int16_t p : powers) {
        DomePacketMailbox mailbox;
        DomePacketReader reader = {};
        domePacketMailboxPut(mailbox, p, 0x0001FFF0u);
        const uint32_t word = domePacketMailboxLoad(mailbox);
        TEST_ASSERT_EQUAL_HEX16(0xFFF0, (uint16_t)word);
        TEST_ASSERT_EQUAL_INT16(p, (int16_t)(uint16_t)(word >> 16));
        TEST_ASSERT_EQUAL_INT16(p, domePacketMailboxTake(mailbox, word, reader, 0x0001FFF5u).power);
    }
    DomePacketMailbox mailbox;
    domePacketMailboxPut(mailbox, 500, 0);
    TEST_ASSERT_EQUAL_INT16(127, (int16_t)(uint16_t)(domePacketMailboxLoad(mailbox) >> 16));
    domePacketMailboxPut(mailbox, -32768, 0);
    TEST_ASSERT_EQUAL_INT16(-127, (int16_t)(uint16_t)(domePacketMailboxLoad(mailbox) >> 16));
    TEST_ASSERT_NOT_EQUAL(kDomePacketMailboxEmpty, domePacketMailboxLoad(mailbox));
}

// The wake byte: before 2 s every tick is a dome stop, from an empty slot too;
// at 2 s the byte goes once with no dome packet that tick, then never again;
// the dome resumes the next tick.
void test_wake_goes_once_after_2s_and_only_stops_go_before_it() {
    DomePacketMailbox mailbox;
    DomePacketReader reader = {};
    domePacketMailboxRequestWake(mailbox);

    DomePacketTick tick = takeAt(mailbox, reader, 0);
    TEST_ASSERT_FALSE(tick.sendWake);
    TEST_ASSERT_TRUE(tick.sendDome);
    TEST_ASSERT_EQUAL_INT16(0, tick.power);

    domePacketMailboxPut(mailbox, 50, 1990);
    tick = takeAt(mailbox, reader, 1999);
    TEST_ASSERT_FALSE(tick.sendWake);
    TEST_ASSERT_TRUE(tick.sendDome);
    TEST_ASSERT_EQUAL_INT16(0, tick.power);

    domePacketMailboxPut(mailbox, 50, 2000);
    tick = takeAt(mailbox, reader, 2000);
    TEST_ASSERT_TRUE(tick.sendWake);
    TEST_ASSERT_FALSE(tick.sendDome);

    domePacketMailboxRequestWake(mailbox);
    domePacketMailboxPut(mailbox, 50, 2020);
    tick = takeAt(mailbox, reader, 2020);
    TEST_ASSERT_FALSE(tick.sendWake);
    TEST_ASSERT_TRUE(tick.sendDome);
    TEST_ASSERT_EQUAL_INT16(50, tick.power);
}

// A full-scale power left in the slot before 2 s still goes out as a stop, at
// either end of the scale, and the slot is carried whole once the byte has gone.
void test_nonzero_slot_before_2s_goes_out_as_a_stop() {
    const int16_t powers[] = {127, -127};
    for (int16_t p : powers) {
        DomePacketMailbox mailbox;
        DomePacketReader reader = {};
        domePacketMailboxRequestWake(mailbox);
        for (uint32_t now = 0; now < kDomeWakeEarliestMs; now += 20) {
            domePacketMailboxPut(mailbox, p, now);
            const DomePacketTick tick = takeAt(mailbox, reader, now);
            TEST_ASSERT_FALSE(tick.sendWake);
            TEST_ASSERT_TRUE(tick.sendDome);
            TEST_ASSERT_EQUAL_INT16(0, tick.power);
        }
        TEST_ASSERT_FALSE(reader.staleLatched);
        TEST_ASSERT_TRUE(takeAt(mailbox, reader, kDomeWakeEarliestMs).sendWake);
        domePacketMailboxPut(mailbox, p, kDomeWakeEarliestMs + 20);
        TEST_ASSERT_EQUAL_INT16(p, takeAt(mailbox, reader, kDomeWakeEarliestMs + 20).power);
    }

    // A word already stale before 2 s is not judged at all: the pre-wake tick
    // is a stop without reading the age, so the stale latch stays clear.
    DomePacketMailbox mailbox;
    DomePacketReader reader = {};
    domePacketMailboxRequestWake(mailbox);
    domePacketMailboxPut(mailbox, 60, 0);
    const DomePacketTick tick = takeAt(mailbox, reader, 1000);
    TEST_ASSERT_TRUE(tick.sendDome);
    TEST_ASSERT_EQUAL_INT16(0, tick.power);
    TEST_ASSERT_FALSE(reader.staleLatched);
}

// The one order both SyRen paths share: Stop until 2 s, Wake once at 2 s, Sent
// after, and Sent stays even when the clock reads early again.
void test_wake_step_stops_then_wakes_once_then_stays_sent() {
    bool wakeSent = false;
    TEST_ASSERT_EQUAL(DomeWakeStep::Stop, domeWakeStep(wakeSent, 0));
    TEST_ASSERT_EQUAL(DomeWakeStep::Stop, domeWakeStep(wakeSent, kDomeWakeEarliestMs - 1));
    TEST_ASSERT_FALSE(wakeSent);
    TEST_ASSERT_EQUAL(DomeWakeStep::Wake, domeWakeStep(wakeSent, kDomeWakeEarliestMs));
    TEST_ASSERT_TRUE(wakeSent);
    TEST_ASSERT_EQUAL(DomeWakeStep::Sent, domeWakeStep(wakeSent, kDomeWakeEarliestMs));
    TEST_ASSERT_EQUAL(DomeWakeStep::Sent, domeWakeStep(wakeSent, 0));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_empty_slot_sends_no_dome_packet);
    RUN_TEST(test_latest_put_wins);
    RUN_TEST(test_stale_after_100ms_sends_a_stop);
    RUN_TEST(test_stale_word_does_not_alias_fresh_after_16_bit_wrap);
    RUN_TEST(test_stamp_just_ahead_of_now_is_fresh);
    RUN_TEST(test_one_word_carries_power_and_stamp_whole);
    RUN_TEST(test_wake_goes_once_after_2s_and_only_stops_go_before_it);
    RUN_TEST(test_nonzero_slot_before_2s_goes_out_as_a_stop);
    RUN_TEST(test_wake_step_stops_then_wakes_once_then_stays_sent);
    return UNITY_END();
}
