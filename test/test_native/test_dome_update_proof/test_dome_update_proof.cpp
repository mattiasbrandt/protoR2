// =============================================================================
// test/test_native/test_dome_update_proof/test_dome_update_proof.cpp
//
// The self-proving update (astropixels/src/update/update_rules.h) as a pure
// function, each case followed by a second start on the bootloader stand-in
// (test/stubs/include/ota_bootloader_model.h): a new image is kept only after
// 30 s of owner-loop time with no start-up fault in the dome's own parts, and
// a missing network is never a fault.
// =============================================================================
#include <unity.h>

#include "../../../astropixels/src/owner_loop.h"
#include "ota_bootloader_model.h"

namespace {

// A USB install, then the first update over WiFi: the new image in ota_1 is
// booted, pending, with the USB image in ota_0 behind it.
OtaBootloaderModel afterAnUpdate() {
    OtaBootloaderModel m = {};
    m.usbInstall();
    m.upload();
    m.boot();
    return m;
}

// Runs the proof as the owner loop does, once a pass, for `forMs` of loop
// time, and applies what it asks for. Returns the last step.
DomeProof runProof(OtaBootloaderModel& m, uint32_t startFaults, uint32_t forMs) {
    DomeProof step = DomeProof::kNothingToProve;
    for (uint32_t loopMs = 0; loopMs <= forMs; loopMs += kDomeLoopPeriodMs) {
        const DomeProofInputs in = {m.runningState(), true, loopMs, startFaults};
        step = domeProofStep(in);
        if (step == DomeProof::kProven) {
            m.markValid();
        }
    }
    return step;
}

}  // namespace

void setUp(void) {
}

void tearDown(void) {
}

void test_30_s_with_no_fault_proves_the_image_and_the_second_start_keeps_it(void) {
    OtaBootloaderModel m = afterAnUpdate();
    TEST_ASSERT_EQUAL_INT(1, m.running);
    TEST_ASSERT_EQUAL_STRING("pending", domeUpdateStateWord(m.runningState()));

    const DomeProofInputs early = {m.runningState(), true, kDomeProofMs - 1, 0};
    TEST_ASSERT_EQUAL_INT((int)DomeProof::kWaiting, (int)domeProofStep(early));

    TEST_ASSERT_EQUAL_INT((int)DomeProof::kNothingToProve,
                          (int)runProof(m, 0, kDomeProofMs + kDomeLoopPeriodMs));
    TEST_ASSERT_EQUAL_STRING("proven", domeUpdateStateWord(m.runningState()));

    m.boot();
    TEST_ASSERT_EQUAL_INT(1, m.running);
    TEST_ASSERT_EQUAL_STRING("proven", domeUpdateStateWord(m.runningState()));
}

void test_a_web_server_that_could_not_start_leaves_it_pending_and_the_second_start_returns_the_previous(void) {
    OtaBootloaderModel m = afterAnUpdate();
    TEST_ASSERT_EQUAL_INT((int)DomeProof::kHeld,
                          (int)runProof(m, kDomeStartFaultWebServer, 2 * kDomeProofMs));
    TEST_ASSERT_EQUAL_STRING("pending", domeUpdateStateWord(m.runningState()));

    m.boot();
    TEST_ASSERT_EQUAL_INT(0, m.running);
}

void test_a_web_server_not_started_for_want_of_a_network_is_proven_and_kept(void) {
    // A dome still waiting for its network has asked nothing of the web
    // server, so no start step failed: nothing sets a fault.
    OtaBootloaderModel m = afterAnUpdate();
    runProof(m, 0, kDomeProofMs);
    TEST_ASSERT_EQUAL_STRING("proven", domeUpdateStateWord(m.runningState()));

    m.boot();
    TEST_ASSERT_EQUAL_INT(1, m.running);
}

void test_nothing_marks_the_image_invalid_for_a_network_reason(void) {
    // However long the dome waits for its network, the proof only ever waits
    // or proves: it has no step that marks an image invalid, and no fault bit
    // is a network's.
    OtaBootloaderModel m = afterAnUpdate();
    for (uint32_t loopMs = 0; loopMs <= 10u * 60u * 1000u; loopMs += 1000) {
        const DomeProofInputs in = {m.runningState(), true, loopMs, 0};
        const DomeProof step = domeProofStep(in);
        TEST_ASSERT_TRUE(step == DomeProof::kWaiting || step == DomeProof::kProven ||
                         step == DomeProof::kNothingToProve);
        if (step == DomeProof::kProven) {
            m.markValid();
        }
    }
    TEST_ASSERT_NOT_EQUAL((int)DomeSlotState::kInvalid, (int)m.runningState());
    m.boot();
    TEST_ASSERT_EQUAL_INT(1, m.running);
    TEST_ASSERT_EQUAL_UINT32(kDomeStartFaultWebServer, kDomeStartFaultsAll);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_30_s_with_no_fault_proves_the_image_and_the_second_start_keeps_it);
    RUN_TEST(test_a_web_server_that_could_not_start_leaves_it_pending_and_the_second_start_returns_the_previous);
    RUN_TEST(test_a_web_server_not_started_for_want_of_a_network_is_proven_and_kept);
    RUN_TEST(test_nothing_marks_the_image_invalid_for_a_network_reason);
    return UNITY_END();
}
