// =============================================================================
// test/test_native/test_dome_packet_mailbox/test_dome_packet_mailbox.cpp
//
// Native tests for the dome packet mailbox (#577): latest wins, staleness at
// 100 ms, no torn read, and the one-shot wake request the SyRen backend (#572)
// will call.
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

// The wake byte: held before 2 s with the dome held too, sent once at 2 s with
// no dome packet that tick, then never again; the dome resumes the next tick.
void test_wake_goes_once_after_2s_and_holds_the_dome_until_then() {
    DomePacketMailbox mailbox;
    DomePacketReader reader = {};
    domePacketMailboxRequestWake(mailbox);
    domePacketMailboxPut(mailbox, 50, 1990);

    DomePacketTick tick = takeAt(mailbox, reader, 1999);
    TEST_ASSERT_FALSE(tick.sendWake);
    TEST_ASSERT_FALSE(tick.sendDome);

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

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_empty_slot_sends_no_dome_packet);
    RUN_TEST(test_latest_put_wins);
    RUN_TEST(test_stale_after_100ms_sends_a_stop);
    RUN_TEST(test_stale_word_does_not_alias_fresh_after_16_bit_wrap);
    RUN_TEST(test_stamp_just_ahead_of_now_is_fresh);
    RUN_TEST(test_one_word_carries_power_and_stamp_whole);
    RUN_TEST(test_wake_goes_once_after_2s_and_holds_the_dome_until_then);
    return UNITY_END();
}
