// =============================================================================
// test/test_native/test_drive_backend/test_drive_backend.cpp
//
// The Foot Drive backend seam (include/drive_backend.h). The seam takes
// (speed, steer) and the hoverboard wire takes (steer, speed), so the encode
// step is where a transposition would land -- and a transposition there turns
// a throttle command into a spin on a real droid without failing a build.
//
// Below the seam for the Flipsky Mini V6 MK5 (#543): the Foot Mixer's output as
// an R/C pulse per foot (include/foot_pulse.h), and which backend a stored Foot
// Drive member binds (src/tasks/drive_foot_member.cpp). The native build is an
// artoo-esp32 image, so the Flipsky Mini V6 MK5 backend itself is not linked
// here; what it calls is pure and is proven below.
//
// The Sabertooth's send path the same way (#571): the profile is held by
// static_asserts in src/drivers/drive_backend_sabertooth.cpp, and the bytes
// one tick puts on the wire come from the pure step that backend calls
// (include/sabertooth_feet.h). artoo-esp32 carries the Sabertooth since #574,
// so the native build links its row and binds it below.
// =============================================================================
#include <unity.h>

#include <cstring>

#include "component_registry.h"
#include "config.h"
#include "drive_arbiter.h"
#include "drive_arbiter_test_hooks.h"  // driveArbiterReset()
#include "drive_backend.h"
#include "drive_foot_member.h"
#include "failsafe_gate.h"
#include "foot_mixer.h"
#include "foot_pulse.h"
#include "hoverboard_uart.h"
#include "sabertooth_feet.h"

void setUp() {}
void tearDown() {}

void test_encode_maps_speed_and_steer_onto_the_wire_fields() {
    uint8_t buf[DRIVE_BACKEND_FRAME_MAX_BYTES] = {};
    const size_t len = hoverboardDriveEncode(buf, sizeof(buf), /*speed=*/123, /*steer=*/-45);
    TEST_ASSERT_EQUAL_UINT(8, len);

    uint16_t start = 0;
    int16_t steer = 0;
    int16_t speed = 0;
    uint16_t checksum = 0;
    memcpy(&start, buf + 0, sizeof(start));
    memcpy(&steer, buf + 2, sizeof(steer));
    memcpy(&speed, buf + 4, sizeof(speed));
    memcpy(&checksum, buf + 6, sizeof(checksum));

    TEST_ASSERT_EQUAL_HEX16(0xABCD, start);
    TEST_ASSERT_EQUAL_INT16(-45, steer);
    TEST_ASSERT_EQUAL_INT16(123, speed);
    TEST_ASSERT_EQUAL_HEX16(calcHoverboardChecksum(-45, 123), checksum);
}

void test_encode_refuses_a_buffer_too_small_for_a_whole_frame() {
    uint8_t buf[DRIVE_BACKEND_FRAME_MAX_BYTES] = {};
    memset(buf, 0xEE, sizeof(buf));

    TEST_ASSERT_EQUAL_UINT(0, hoverboardDriveEncode(buf, 7, 100, 100));
    // A partial frame on the wire is worse than no frame: the far end would
    // resync mid-command. Nothing may be written when the answer is 0.
    for (size_t i = 0; i < sizeof(buf); ++i) {
        TEST_ASSERT_EQUAL_HEX8(0xEE, buf[i]);
    }
    TEST_ASSERT_EQUAL_UINT(0, hoverboardDriveEncode(nullptr, sizeof(buf), 100, 100));
}

// The same relation include/drive_backend.h static_asserts, asserted at
// runtime so a suite failure names it rather than a build error naming a macro
// expansion. The generic tick is what guarantees continuity; the backend only
// declares how long its far end will wait.
void test_the_generic_tick_feeds_the_backend_inside_its_own_deadline() {
    TEST_ASSERT_LESS_OR_EQUAL_UINT16(kHoverboardDriveProfile.continuityDeadlineMs, DRIVE_FRAME_PERIOD_MS);
    TEST_ASSERT_GREATER_THAN_UINT16(0, DRIVE_FRAME_PERIOD_MS);
}

// DriveTask polls the wire only when the profile says the far end reports, and
// the Foot Drive page shows the readings only when the registry row says so.
// The profile reads its answer from that row, so the two are one declaration;
// this pins that the hoverboard's is "reports" on both sides.
void test_the_profile_reports_feedback_exactly_as_its_registry_row_declares() {
    TEST_ASSERT_TRUE(kHoverboardDriveProfile.reportsFeedback);
    TEST_ASSERT_EQUAL(kHoverboardDriveProfile.reportsFeedback,
                      (componentPartCapabilities(kHoverboardDriveProfile.id) & DRIVE_CAP_REPORTS_FEEDBACK) != 0);
}

// ---- Flipsky Mini V6 MK5 over R/C PWM (#543) --------------------------------

namespace {

int mockMux = 0;

// Both feet's pulses for one resolved command, as the backend's send() makes
// them: the Foot Mixer, then one pulse per foot.
struct FeetPulse {
    uint16_t left;
    uint16_t right;
};

FeetPulse feetPulseFor(int16_t speed, int16_t steer, int16_t speedLimitMax,
                       const FootMixSettings& settings) {
    const FootMix feet = footMix(speed, steer, speedLimitMax, settings);
    return {footCommandToPulseUs(feet.left), footCommandToPulseUs(feet.right)};
}

}  // namespace

// A zero frame is a stop on both feet in every setting combination, and the
// pulse begin() attaches both feet with, before the first send, is that same
// neutral.
void test_a_zero_frame_and_boot_leave_both_feet_on_the_neutral_pulse() {
    TEST_ASSERT_EQUAL_UINT16(1500, FOOT_PULSE_NEUTRAL_US);
    for (uint8_t bits = 0; bits < 8; ++bits) {
        const FootMixSettings settings = {(bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0};
        const FeetPulse pulse = feetPulseFor(0, 0, SPEED_LIMIT_MAX, settings);
        TEST_ASSERT_EQUAL_UINT16(FOOT_PULSE_NEUTRAL_US, pulse.left);
        TEST_ASSERT_EQUAL_UINT16(FOOT_PULSE_NEUTRAL_US, pulse.right);
    }
}

// The estop zeroes the command above the seam; what reaches the feet is the
// neutral pulse, every tick it stays latched.
void test_an_estop_leaves_both_feet_on_the_neutral_pulse() {
    failsafeInit(&mockMux);
    driveArbiterInit(&mockMux);
    driveArbiterReset();
    driveArbiterSubmit(DriveSource::RC, 500, 300, 1000);
    failsafeTrigger(FailsafeLayer::ESTOP);

    const DriveArbiterConfig cfg = {.speedLimitMax = 600, .webDriveTimeoutMs = 500,
                                    .rcDriveTimeoutMs = 5000};
    const DriveOutput out = driveArbiterResolve(cfg, 1010);
    const FeetPulse pulse = feetPulseFor(out.speed, out.steer, cfg.speedLimitMax, {false, false, false});

    TEST_ASSERT_TRUE(out.failsafeActive);
    TEST_ASSERT_EQUAL_UINT16(FOOT_PULSE_NEUTRAL_US, pulse.left);
    TEST_ASSERT_EQUAL_UINT16(FOOT_PULSE_NEUTRAL_US, pulse.right);

    failsafeClearEstop();
    driveArbiterReset();
}

// 500 us of travel for 1000 of command either side of 1500 us: the pulse's
// share of its half-range is the duty (#532).
void test_the_pulse_width_tracks_the_foot_duty_linearly() {
    TEST_ASSERT_EQUAL_UINT16(1000, footCommandToPulseUs(-1000));
    TEST_ASSERT_EQUAL_UINT16(1200, footCommandToPulseUs(-600));
    TEST_ASSERT_EQUAL_UINT16(1800, footCommandToPulseUs(600));
    TEST_ASSERT_EQUAL_UINT16(2000, footCommandToPulseUs(1000));
    for (int32_t command = -1000; command <= 1000; command += 2) {
        TEST_ASSERT_EQUAL_UINT16((uint16_t)(1500 + command / 2),
                                 footCommandToPulseUs((int16_t)command));
    }
    // Past full scale the pulse stays at the ESC's ends.
    TEST_ASSERT_EQUAL_UINT16(1000, footCommandToPulseUs(INT16_MIN));
    TEST_ASSERT_EQUAL_UINT16(2000, footCommandToPulseUs(INT16_MAX));
}

// The cap held above the driver reaches the wire: no command, setting or
// limit puts a pulse further from neutral than the cap's share of the travel,
// and a limit above SPEED_LIMIT_MAX is still held to SPEED_LIMIT_MAX.
void test_the_speed_cap_holds_on_the_pulse_below_the_seam() {
    const int16_t inputs[] = {INT16_MIN, -1000, -600, 0, 600, 1000, INT16_MAX};
    const int16_t limits[] = {0, 300, SPEED_LIMIT_MAX, 1000, INT16_MAX};
    for (int16_t limit : limits) {
        const int32_t bound = limit > SPEED_LIMIT_MAX ? SPEED_LIMIT_MAX : limit;
        const int32_t maxPulse = FOOT_PULSE_NEUTRAL_US + bound / 2;
        const int32_t minPulse = FOOT_PULSE_NEUTRAL_US - bound / 2;
        for (uint8_t bits = 0; bits < 8; ++bits) {
            const FootMixSettings settings = {(bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0};
            for (int16_t speed : inputs) {
                for (int16_t steer : inputs) {
                    const FeetPulse pulse = feetPulseFor(speed, steer, limit, settings);
                    TEST_ASSERT_LESS_OR_EQUAL_INT32(maxPulse, pulse.left);
                    TEST_ASSERT_GREATER_OR_EQUAL_INT32(minPulse, pulse.left);
                    TEST_ASSERT_LESS_OR_EQUAL_INT32(maxPulse, pulse.right);
                    TEST_ASSERT_GREATER_OR_EQUAL_INT32(minPulse, pulse.right);
                }
            }
        }
    }
}

// The member stored before the reboot is the one bound after it. Natively the
// image is artoo-esp32's, whose selectable Foot Drives are the hoverboard and
// the Sabertooth (#574); on firebeetle2 the Flipsky Mini V6 MK5's row is bound
// by the same lookup, which drive_foot_member.cpp's static_assert holds to the
// registry. A
// stored Foot Drive protocol the member does not speak changes nothing: the
// hoverboard has one backend whatever the Setting says (#544).
void test_the_stored_foot_drive_member_is_the_one_bound_at_boot() {
    const ComponentPartEntry* hoverboard = componentPartById(kHoverboardRegistryId);
    TEST_ASSERT_NOT_NULL(hoverboard);

    driveBindFootDriveMember(hoverboard->value, (uint8_t)FootDriveProtocol::VescUart);

    TEST_ASSERT_EQUAL_PTR(hoverboard, driveActiveFootDriveMember().part);
    TEST_ASSERT_EQUAL_PTR(&kHoverboardDriveBackend, driveActiveFootDriveMember().backend);
}

// A droid that never chose a Foot Drive boots on the hoverboard, as before.
void test_the_hoverboard_stays_the_default_foot_drive() {
    const ComponentPartEntry* hoverboard = componentPartById(kHoverboardRegistryId);
    TEST_ASSERT_NOT_NULL(hoverboard);
    TEST_ASSERT_EQUAL_UINT8(hoverboard->value,
                            componentCategoryDefaultMember(COMPONENT_CATEGORY_FOOT_DRIVE));

    driveBindFootDriveMember(COMPONENT_MEMBER_NONE, (uint8_t)FootDriveProtocol::RcPwm);

    TEST_ASSERT_EQUAL_PTR(hoverboard, driveActiveFootDriveMember().part);
    TEST_ASSERT_EQUAL_PTR(&kHoverboardDriveBackend, driveActiveFootDriveMember().backend);
}

// ---- Sabertooth in packet serial (#571) -----------------------------------

// A turn, mixed: speed 500 and steer 300 under the default cap of 600 mix to
// left 600, right 200, which leave as 76 and 25 of 127, the left foot on
// motor 1 (command 0) and the right on motor 2 (command 4), both to address
// 128, each with its 7-bit checksum.
void test_a_mixed_command_leaves_as_two_independent_packets_to_the_feet() {
    uint8_t buf[DRIVE_BACKEND_FRAME_MAX_BYTES] = {};
    const size_t len = sabertoothFeetEncode(buf, sizeof(buf), 500, 300, 600, {false, false, false});
    const uint8_t expected[] = {128, 0, 76, 76, 128, 4, 25, 29};
    TEST_ASSERT_EQUAL_UINT(sizeof(expected), len);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, buf, sizeof(expected));
}

// The builder's Swap and Reverse reach the wire. Swap puts the 200 on the left
// output, motor 1, and the 600 on motor 2; Reverse left then negates the left
// output, so motor 1 leaves backward (command 1) and motor 2 forward.
void test_swap_and_reverse_reach_the_packets() {
    uint8_t buf[DRIVE_BACKEND_FRAME_MAX_BYTES] = {};
    const FootMixSettings swapReverseLeft = {/*reverseLeft=*/true, /*reverseRight=*/false, /*swap=*/true};
    const size_t len = sabertoothFeetEncode(buf, sizeof(buf), 500, 300, 600, swapReverseLeft);
    const uint8_t expected[] = {128, 1, 25, 26, 128, 4, 76, 80};
    TEST_ASSERT_EQUAL_UINT(sizeof(expected), len);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, buf, sizeof(expected));
}

// A zero frame is a stop on both motors in every setting combination.
void test_a_zero_frame_is_a_stop_packet_to_both_motors() {
    const uint8_t expected[] = {128, 0, 0, 0, 128, 4, 0, 4};
    for (uint8_t bits = 0; bits < 8; ++bits) {
        const FootMixSettings settings = {(bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0};
        uint8_t buf[DRIVE_BACKEND_FRAME_MAX_BYTES] = {};
        TEST_ASSERT_EQUAL_UINT(sizeof(expected), sabertoothFeetEncode(buf, sizeof(buf), 0, 0, 600, settings));
        TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, buf, sizeof(expected));
    }
}

// One foot's packet without the other's is never produced.
void test_the_feet_encode_refuses_a_buffer_short_of_both_packets() {
    uint8_t buf[DRIVE_BACKEND_FRAME_MAX_BYTES];
    memset(buf, 0xEE, sizeof(buf));
    TEST_ASSERT_EQUAL_UINT(0, sabertoothFeetEncode(buf, kSabertoothFeetFrameLen - 1, 500, 300, 600, {}));
    for (size_t i = 0; i < sizeof(buf); ++i) {
        TEST_ASSERT_EQUAL_HEX8(0xEE, buf[i]);
    }
    TEST_ASSERT_EQUAL_UINT(0, sabertoothFeetEncode(nullptr, sizeof(buf), 500, 300, 600, {}));
}

// What the profile reads from the registry row: packet serial, and nothing
// reported back (#568).
void test_the_sabertooth_row_speaks_packet_serial_and_reports_nothing() {
    const ComponentPartEntry* sabertooth = componentPartById("sabertooth_2x32");
    TEST_ASSERT_NOT_NULL(sabertooth);
    TEST_ASSERT_EQUAL_STRING("de_packet_serial", sabertooth->protocol);
    TEST_ASSERT_FALSE(driveBackendReportsFeedback("sabertooth_2x32"));
}

// artoo-esp32's binding (#574): a stored Sabertooth boots on the Sabertooth's
// backend row, on S1 like the hoverboard it replaces.
void test_a_stored_sabertooth_binds_the_sabertooth_backend() {
    const ComponentPartEntry* sabertooth = componentPartById(kSabertoothRegistryId);
    TEST_ASSERT_NOT_NULL(sabertooth);
    TEST_ASSERT_TRUE(componentPartIsSelectable(*sabertooth));

    driveBindFootDriveMember(sabertooth->value, (uint8_t)FootDriveProtocol::RcPwm);

    TEST_ASSERT_EQUAL_PTR(sabertooth, driveActiveFootDriveMember().part);
    TEST_ASSERT_EQUAL_PTR(&kSabertoothDriveBackend, driveActiveFootDriveMember().backend);
}

#if !PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
// A Flipsky Mini V6 MK5 stored on a board without its Board Capability Gate --
// carried across from another image -- is refused: the board boots on the
// hoverboard rather than on a backend it does not link.
void test_a_flipsky_selection_without_the_gate_is_refused() {
    const ComponentPartEntry* flipsky = componentPartById("flipsky_vesc");
    TEST_ASSERT_NOT_NULL(flipsky);
    TEST_ASSERT_FALSE(componentPartIsSelectable(*flipsky));

    driveBindFootDriveMember(flipsky->value, (uint8_t)FootDriveProtocol::VescUart);

    TEST_ASSERT_EQUAL_STRING(kHoverboardRegistryId, driveActiveFootDriveMember().part->id);
    TEST_ASSERT_EQUAL_PTR(&kHoverboardDriveBackend, driveActiveFootDriveMember().backend);
}
#endif

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_encode_maps_speed_and_steer_onto_the_wire_fields);
    RUN_TEST(test_encode_refuses_a_buffer_too_small_for_a_whole_frame);
    RUN_TEST(test_the_generic_tick_feeds_the_backend_inside_its_own_deadline);
    RUN_TEST(test_the_profile_reports_feedback_exactly_as_its_registry_row_declares);
    RUN_TEST(test_a_zero_frame_and_boot_leave_both_feet_on_the_neutral_pulse);
    RUN_TEST(test_an_estop_leaves_both_feet_on_the_neutral_pulse);
    RUN_TEST(test_the_pulse_width_tracks_the_foot_duty_linearly);
    RUN_TEST(test_the_speed_cap_holds_on_the_pulse_below_the_seam);
    RUN_TEST(test_the_stored_foot_drive_member_is_the_one_bound_at_boot);
    RUN_TEST(test_the_hoverboard_stays_the_default_foot_drive);
    RUN_TEST(test_a_mixed_command_leaves_as_two_independent_packets_to_the_feet);
    RUN_TEST(test_swap_and_reverse_reach_the_packets);
    RUN_TEST(test_a_zero_frame_is_a_stop_packet_to_both_motors);
    RUN_TEST(test_the_feet_encode_refuses_a_buffer_short_of_both_packets);
    RUN_TEST(test_the_sabertooth_row_speaks_packet_serial_and_reports_nothing);
    RUN_TEST(test_a_stored_sabertooth_binds_the_sabertooth_backend);
#if !PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
    RUN_TEST(test_a_flipsky_selection_without_the_gate_is_refused);
#endif
    return UNITY_END();
}
