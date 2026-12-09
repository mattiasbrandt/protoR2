// =============================================================================
// test/test_native/test_de_packet/test_de_packet.cpp
//
// Native tests for the Dimension Engineering packet serial encoder (#570).
//
// Every expected byte is derived from the wire facts in #570 and
// docs/spec-sheets/sabertooth-syren-packet-serial.md; each test names the
// section it checks.
// =============================================================================
#include <unity.h>
#include <initializer_list>
#include <string.h>

#include "de_packet.h"

void setUp() {}
void tearDown() {}

namespace {

void assertFrame(const uint8_t* buf, uint8_t address, uint8_t command,
                 uint8_t data, uint8_t checksum) {
    TEST_ASSERT_EQUAL_HEX8(address, buf[0]);
    TEST_ASSERT_EQUAL_HEX8(command, buf[1]);
    TEST_ASSERT_EQUAL_HEX8(data, buf[2]);
    TEST_ASSERT_EQUAL_HEX8(checksum, buf[3]);
}

}  // namespace

// ---------------------------------------------------------------------------
// Spec sheet 6.2: checksum = (address + command + data) & 0b01111111.
// ---------------------------------------------------------------------------
void test_checksum_matches_manual_worked_example() {
    // The manual's example: address 130, command 0, speed 64 ->
    // 194 = 0b11000010, masked to 0b01000010.
    TEST_ASSERT_EQUAL_HEX8(0x42, deChecksum(130, 0, 64));
}

void test_checksum_masks_after_eight_bit_wrap() {
    // 135 + 127 + 127 = 389; & 0x7F = 5.
    TEST_ASSERT_EQUAL_HEX8(5, deChecksum(135, 127, 127));
    TEST_ASSERT_EQUAL_HEX8(0, deChecksum(128, 0, 0));
}

// ---------------------------------------------------------------------------
// Spec sheet 6.3: motor 1 cmd 0 forward / 1 backward, motor 2 cmd 4 / 5,
// data 0..127. #564: full scale is 127, not the library's 126 clamp.
// ---------------------------------------------------------------------------
void test_motor_one_both_directions_full_scale() {
    uint8_t buf[kDeFrameLen];
    TEST_ASSERT_EQUAL(kDeFrameLen, deEncodeMotor(buf, sizeof(buf), 128, DeMotor::One, 127));
    assertFrame(buf, 128, 0, 127, (128 + 0 + 127) & 0x7F);
    TEST_ASSERT_EQUAL(kDeFrameLen, deEncodeMotor(buf, sizeof(buf), 128, DeMotor::One, -127));
    assertFrame(buf, 128, 1, 127, (128 + 1 + 127) & 0x7F);
}

void test_motor_two_both_directions_full_scale() {
    uint8_t buf[kDeFrameLen];
    TEST_ASSERT_EQUAL(kDeFrameLen, deEncodeMotor(buf, sizeof(buf), 128, DeMotor::Two, 127));
    assertFrame(buf, 128, 4, 127, (128 + 4 + 127) & 0x7F);
    TEST_ASSERT_EQUAL(kDeFrameLen, deEncodeMotor(buf, sizeof(buf), 128, DeMotor::Two, -127));
    assertFrame(buf, 128, 5, 127, (128 + 5 + 127) & 0x7F);
}

void test_motor_zero_is_forward_stop() {
    // A stop is a zero-power independent frame (#564): forward command, data 0.
    uint8_t buf[kDeFrameLen];
    TEST_ASSERT_EQUAL(kDeFrameLen, deEncodeMotor(buf, sizeof(buf), 128, DeMotor::One, 0));
    assertFrame(buf, 128, 0, 0, 0);
    TEST_ASSERT_EQUAL(kDeFrameLen, deEncodeMotor(buf, sizeof(buf), 129, DeMotor::Two, 0));
    assertFrame(buf, 129, 4, 0, (129 + 4) & 0x7F);
}

void test_motor_power_beyond_full_scale_clamps_to_127() {
    // Data is 0..127 (spec sheet 6.1); a larger byte would read as an address.
    uint8_t buf[kDeFrameLen];
    deEncodeMotor(buf, sizeof(buf), 128, DeMotor::One, 32767);
    assertFrame(buf, 128, 0, 127, (128 + 127) & 0x7F);
    deEncodeMotor(buf, sizeof(buf), 128, DeMotor::Two, -32768);
    assertFrame(buf, 128, 5, 127, (128 + 5 + 127) & 0x7F);
}

// ---------------------------------------------------------------------------
// #570 (pin, "Scale input"): one foot's -1000..1000 maps to data 0..127;
// 1000 -> 127, 0 -> 0, the default cap 600 -> 76 (60 %), held to +/-1000 first.
// ---------------------------------------------------------------------------
void test_foot_command_scale_ends_zero_and_default_cap() {
    TEST_ASSERT_EQUAL_INT16(127, deFootCommandToPower(1000));
    TEST_ASSERT_EQUAL_INT16(-127, deFootCommandToPower(-1000));
    TEST_ASSERT_EQUAL_INT16(0, deFootCommandToPower(0));
    // 600 is the default cap, SPEED_LIMIT_MAX in include/config.h.
    TEST_ASSERT_EQUAL_INT16(76, deFootCommandToPower(600));
    TEST_ASSERT_EQUAL_INT16(-76, deFootCommandToPower(-600));
    // Beyond the seam's range: held to +/-1000 first.
    TEST_ASSERT_EQUAL_INT16(127, deFootCommandToPower(32767));
    TEST_ASSERT_EQUAL_INT16(-127, deFootCommandToPower(-32768));
}

void test_foot_motor_frames_at_both_ends() {
    uint8_t buf[kDeFrameLen];
    TEST_ASSERT_EQUAL(kDeFrameLen,
        deEncodeFootMotor(buf, sizeof(buf), kDeAddressFeet, DeMotor::One, 1000));
    assertFrame(buf, 128, 0, 127, (128 + 0 + 127) & 0x7F);
    TEST_ASSERT_EQUAL(kDeFrameLen,
        deEncodeFootMotor(buf, sizeof(buf), kDeAddressFeet, DeMotor::Two, -1000));
    assertFrame(buf, 128, 5, 127, (128 + 5 + 127) & 0x7F);
    TEST_ASSERT_EQUAL(kDeFrameLen,
        deEncodeFootMotor(buf, sizeof(buf), kDeAddressFeet, DeMotor::One, 600));
    assertFrame(buf, 128, 0, 76, (128 + 0 + 76) & 0x7F);
    TEST_ASSERT_EQUAL(kDeFrameLen,
        deEncodeFootMotor(buf, sizeof(buf), kDeAddressFeet, DeMotor::One, 0));
    assertFrame(buf, 128, 0, 0, 0);
}

// ---------------------------------------------------------------------------
// Spec sheet 7.1 / #563: command 14, 1 unit per 100 ms, 200 ms = data 2.
// ---------------------------------------------------------------------------
void test_serial_timeout_frame_is_200ms() {
    uint8_t buf[kDeFrameLen];
    TEST_ASSERT_EQUAL(kDeFrameLen, deEncodeSerialTimeout(buf, sizeof(buf), kDeAddressFeet));
    assertFrame(buf, 128, 14, 2, (128 + 14 + 2) & 0x7F);
}

// ---------------------------------------------------------------------------
// Spec sheet 6.4 / #562: the wake byte is a lone 0xAA, not framed.
// ---------------------------------------------------------------------------
void test_wake_is_lone_0xAA() {
    uint8_t buf[kDeFrameLen];
    memset(buf, 0x55, sizeof(buf));
    TEST_ASSERT_EQUAL(1, deEncodeWake(buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_HEX8(0xAA, buf[0]);
    TEST_ASSERT_EQUAL_HEX8(0x55, buf[1]);  // nothing after it: no frame
    TEST_ASSERT_EQUAL(0, deEncodeWake(buf, 0));
}

// ---------------------------------------------------------------------------
// hoverboardDriveEncode()'s contract: 0 when the buffer is too small, and no
// partial frame. Spec sheet 6.1: an address outside 128..135 is refused too.
// ---------------------------------------------------------------------------
void test_short_buffer_or_bad_address_writes_nothing() {
    uint8_t buf[kDeFrameLen];
    memset(buf, 0x55, sizeof(buf));
    TEST_ASSERT_EQUAL(0, deEncodeMotor(buf, kDeFrameLen - 1, 128, DeMotor::One, 50));
    TEST_ASSERT_EQUAL(0, deEncodeSerialTimeout(buf, kDeFrameLen - 1, 128));
    TEST_ASSERT_EQUAL(0, deEncodeMotor(buf, sizeof(buf), 127, DeMotor::One, 50));
    TEST_ASSERT_EQUAL(0, deEncodeMotor(buf, sizeof(buf), 136, DeMotor::One, 50));
    TEST_ASSERT_EQUAL(0, deEncodeMotor(nullptr, sizeof(buf), 128, DeMotor::One, 50));
    for (size_t i = 0; i < sizeof(buf); ++i) TEST_ASSERT_EQUAL_HEX8(0x55, buf[i]);
}

// ---------------------------------------------------------------------------
// #570 acceptance: the API cannot express commands 8-11, 15, 16 or 17.
// Why: switching between mixed (8-11) and independent commands stops the
// motors until both mixed values are re-sent (#564), and 15 (baud),
// 16 (ramping) and 17 (deadband) persist in the controller's EEPROM into every
// mode, R/C and analog included (#562, #564). Command 14 with data 0 would
// disable the timeout (spec sheet 7.1). This walks every input of every public
// encoder and records which command bytes and timeout data can reach the wire.
// ---------------------------------------------------------------------------
void test_api_cannot_express_mixed_baud_ramping_or_deadband() {
    bool seen[128] = {};
    uint8_t buf[kDeFrameLen];
    for (int address = kDeAddressMin; address <= kDeAddressMax; ++address) {
        for (int32_t p = -32768; p <= 32767; ++p) {
            for (DeMotor m : {DeMotor::One, DeMotor::Two}) {
                if (deEncodeMotor(buf, sizeof(buf), (uint8_t)address, m, (int16_t)p)) {
                    TEST_ASSERT_TRUE(buf[1] < 128);
                    seen[buf[1]] = true;
                }
                if (deEncodeFootMotor(buf, sizeof(buf), (uint8_t)address, m, (int16_t)p)) {
                    TEST_ASSERT_TRUE(buf[1] < 128);
                    seen[buf[1]] = true;
                }
            }
        }
        TEST_ASSERT_EQUAL(kDeFrameLen, deEncodeSerialTimeout(buf, sizeof(buf), (uint8_t)address));
        TEST_ASSERT_TRUE(buf[2] != 0);  // never "timeout off"
        seen[buf[1]] = true;
    }
    for (int c = 0; c < 128; ++c) {
        const bool allowed = c == 0 || c == 1 || c == 4 || c == 5 || c == 14;
        TEST_ASSERT_EQUAL_MESSAGE(allowed, seen[c], "command reachability");
    }
    for (int c : {8, 9, 10, 11, 15, 16, 17}) TEST_ASSERT_FALSE(seen[c]);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_checksum_matches_manual_worked_example);
    RUN_TEST(test_checksum_masks_after_eight_bit_wrap);
    RUN_TEST(test_motor_one_both_directions_full_scale);
    RUN_TEST(test_motor_two_both_directions_full_scale);
    RUN_TEST(test_motor_zero_is_forward_stop);
    RUN_TEST(test_motor_power_beyond_full_scale_clamps_to_127);
    RUN_TEST(test_foot_command_scale_ends_zero_and_default_cap);
    RUN_TEST(test_foot_motor_frames_at_both_ends);
    RUN_TEST(test_serial_timeout_frame_is_200ms);
    RUN_TEST(test_wake_is_lone_0xAA);
    RUN_TEST(test_short_buffer_or_bad_address_writes_nothing);
    RUN_TEST(test_api_cannot_express_mixed_baud_ramping_or_deadband);
    return UNITY_END();
}
