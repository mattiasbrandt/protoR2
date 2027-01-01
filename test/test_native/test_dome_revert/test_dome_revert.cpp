// =============================================================================
// test/test_native/test_dome_revert/test_dome_revert.cpp
//
// Go back (astropixels/src/update/update_rules.h) as a pure function over slot
// states, with the next start on the bootloader stand-in
// (test/stubs/include/ota_bootloader_model.h): it boots only an other slot
// something vouches for, answers `no previous version` otherwise and `busy`
// while an upload writes, and the two images cannot undo each other.
// =============================================================================
#include <unity.h>

#include "ota_bootloader_model.h"

namespace {

DomeRevertInputs inputsFor(const OtaBootloaderModel& m) {
    DomeRevertInputs in = {};
    in.updateRunning = false;
    in.running = m.runningState();
    in.other = m.otherState();
    in.otherFirmware = ImageFirmware::kProtor2Astropixels;
    in.otherIntact = true;
    return in;
}

// Carries a verdict's flash write out as the device does.
void switchSlots(OtaBootloaderModel& m, DomeRevert verdict) {
    if (verdict == DomeRevert::kBootOther) {
        TEST_ASSERT_TRUE(m.setBoot(m.other()));
    } else if (verdict == DomeRevert::kRollBack) {
        TEST_ASSERT_TRUE(m.markInvalid());
    }
}

// ...then starts again.
void goBack(OtaBootloaderModel& m, DomeRevert verdict) {
    switchSlots(m, verdict);
    m.boot();
}

OtaBootloaderModel provenAfterAnUpdate() {
    OtaBootloaderModel m = {};
    m.usbInstall();
    m.upload();
    m.boot();
    m.markValid();
    return m;
}

}  // namespace

void setUp(void) {
}

void tearDown(void) {
}

void test_it_boots_only_a_valid_other_slot(void) {
    const DomeSlotState refused[] = {DomeSlotState::kNone, DomeSlotState::kNew,
                                     DomeSlotState::kPending, DomeSlotState::kInvalid,
                                     DomeSlotState::kAborted};
    for (DomeSlotState other : refused) {
        DomeRevertInputs in = {false, DomeSlotState::kValid, other,
                               ImageFirmware::kProtor2Astropixels, true};
        TEST_ASSERT_EQUAL_INT((int)DomeRevert::kNoPreviousVersion, (int)domeRevertDecide(in));
    }
    DomeRevertInputs valid = {false, DomeSlotState::kValid, DomeSlotState::kValid,
                              ImageFirmware::kProtor2Astropixels, true};
    TEST_ASSERT_EQUAL_INT((int)DomeRevert::kBootOther, (int)domeRevertDecide(valid));

    // A second upload, proven: ota_1 is behind it, valid.
    OtaBootloaderModel m = provenAfterAnUpdate();
    m.upload();
    m.boot();
    m.markValid();
    TEST_ASSERT_EQUAL_INT(0, m.running);
    TEST_ASSERT_EQUAL_INT((int)DomeSlotState::kValid, (int)m.otherState());
    goBack(m, domeRevertDecide(inputsFor(m)));
    TEST_ASSERT_EQUAL_INT(1, m.running);
}

void test_the_usb_installed_image_behind_the_first_update_can_be_gone_back_to(void) {
    // boot_app0.bin leaves ota_0 with state UNDEFINED, which the bootloader
    // boots as good: the image the builder had before the first WiFi update.
    OtaBootloaderModel m = provenAfterAnUpdate();
    TEST_ASSERT_EQUAL_INT((int)DomeSlotState::kUndefined, (int)m.otherState());
    const DomeRevert verdict = domeRevertDecide(inputsFor(m));
    TEST_ASSERT_EQUAL_INT((int)DomeRevert::kBootOther, (int)verdict);
    goBack(m, verdict);
    TEST_ASSERT_EQUAL_INT(0, m.running);
}

void test_the_slot_behind_a_usb_install_has_nothing_to_go_back_to(void) {
    // Straight after a USB install ota_1 has no entry: whatever is in it,
    // nothing vouches for it.
    OtaBootloaderModel m = {};
    m.usbInstall();
    TEST_ASSERT_EQUAL_INT((int)DomeSlotState::kNone, (int)m.otherState());
    TEST_ASSERT_EQUAL_INT((int)DomeRevert::kNoPreviousVersion, (int)domeRevertDecide(inputsFor(m)));
}

void test_it_answers_no_previous_version_for_a_slot_that_is_not_a_good_dome_image(void) {
    OtaBootloaderModel m = provenAfterAnUpdate();
    DomeRevertInputs foreign = inputsFor(m);
    foreign.otherFirmware = ImageFirmware::kUnknown;  // AstroPixelsPlus has no marker
    TEST_ASSERT_EQUAL_INT((int)DomeRevert::kNoPreviousVersion, (int)domeRevertDecide(foreign));

    DomeRevertInputs body = inputsFor(m);
    body.otherFirmware = ImageFirmware::kProtor2;
    TEST_ASSERT_EQUAL_INT((int)DomeRevert::kNoPreviousVersion, (int)domeRevertDecide(body));

    // Its state vouches for bytes an upload has since begun to overwrite, or
    // that did not verify.
    DomeRevertInputs written = inputsFor(m);
    written.otherIntact = false;
    TEST_ASSERT_EQUAL_INT((int)DomeRevert::kNoPreviousVersion, (int)domeRevertDecide(written));
}

void test_it_answers_busy_during_an_upload(void) {
    OtaBootloaderModel m = provenAfterAnUpdate();
    DomeRevertInputs in = inputsFor(m);
    in.updateRunning = true;
    TEST_ASSERT_EQUAL_INT((int)DomeRevert::kBusy, (int)domeRevertDecide(in));
}

void test_going_back_from_a_pending_image_keeps_the_previous_one_proven(void) {
    // Second update, still being proven. Going back marks it invalid, so the
    // bootloader returns to the valid image behind it without making it prove
    // itself again, and the abandoned image is never offered.
    OtaBootloaderModel m = provenAfterAnUpdate();
    m.upload();
    m.boot();
    TEST_ASSERT_EQUAL_INT((int)DomeSlotState::kPending, (int)m.runningState());
    const DomeRevert verdict = domeRevertDecide(inputsFor(m));
    TEST_ASSERT_EQUAL_INT((int)DomeRevert::kRollBack, (int)verdict);
    goBack(m, verdict);
    TEST_ASSERT_EQUAL_INT(1, m.running);
    TEST_ASSERT_EQUAL_INT((int)DomeSlotState::kValid, (int)m.runningState());
    TEST_ASSERT_EQUAL_INT((int)DomeRevert::kNoPreviousVersion, (int)domeRevertDecide(inputsFor(m)));
}

void test_the_two_images_cannot_undo_each_other(void) {
    // Going back from a proven image starts the older one as new: it proves
    // itself again. If it cannot, the next start returns to the image it left,
    // still valid, and the failed one is no longer offered.
    OtaBootloaderModel m = provenAfterAnUpdate();
    m.upload();
    m.boot();
    m.markValid();
    goBack(m, domeRevertDecide(inputsFor(m)));
    TEST_ASSERT_EQUAL_INT(1, m.running);
    TEST_ASSERT_EQUAL_INT((int)DomeSlotState::kPending, (int)m.runningState());

    m.boot();  // restarted before it was proven
    TEST_ASSERT_EQUAL_INT(0, m.running);
    TEST_ASSERT_EQUAL_INT((int)DomeSlotState::kValid, (int)m.runningState());
    TEST_ASSERT_EQUAL_INT((int)DomeRevert::kNoPreviousVersion, (int)domeRevertDecide(inputsFor(m)));
    m.boot();
    TEST_ASSERT_EQUAL_INT(0, m.running);
}

void test_going_back_twice_before_the_restart_writes_once(void) {
    // The restart comes half a second after the answer, so a second press can
    // land first. Run both presses as the device does: it decides from the
    // slots it read at boot and from its switch latch, then acts on the
    // verdict. A second write would overwrite the running image's own entry,
    // and an older image that then fails would leave nothing proven to boot.
    OtaBootloaderModel m = provenAfterAnUpdate();
    DomeRevertInputs atBoot = inputsFor(m);
    DomeSwitch latch = DomeSwitch::kNone;
    for (int press = 0; press < 2; press++) {
        DomeRevertInputs in = atBoot;
        in.switched = latch;
        const DomeRevert verdict = domeRevertDecide(in);
        switchSlots(m, verdict);
        if (verdict == DomeRevert::kBootOther || verdict == DomeRevert::kRollBack) {
            latch = DomeSwitch::kGoBack;
        }
    }

    m.boot();
    TEST_ASSERT_EQUAL_INT(0, m.running);
    m.boot();  // the older image fails before it is proven
    TEST_ASSERT_EQUAL_INT(1, m.running);
    TEST_ASSERT_EQUAL_INT((int)DomeSlotState::kValid, (int)m.runningState());
}

void test_after_a_completed_upload_there_is_nothing_to_go_back_to_until_the_restart(void) {
    OtaBootloaderModel m = provenAfterAnUpdate();
    DomeRevertInputs in = inputsFor(m);
    in.switched = DomeSwitch::kUpload;
    TEST_ASSERT_EQUAL_INT((int)DomeRevert::kNoPreviousVersion, (int)domeRevertDecide(in));
}

void test_it_answers_busy_while_the_proof_writes(void) {
    OtaBootloaderModel m = provenAfterAnUpdate();
    DomeRevertInputs in = inputsFor(m);
    in.proofWriting = true;
    TEST_ASSERT_EQUAL_INT((int)DomeRevert::kBusy, (int)domeRevertDecide(in));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_it_boots_only_a_valid_other_slot);
    RUN_TEST(test_the_usb_installed_image_behind_the_first_update_can_be_gone_back_to);
    RUN_TEST(test_the_slot_behind_a_usb_install_has_nothing_to_go_back_to);
    RUN_TEST(test_it_answers_no_previous_version_for_a_slot_that_is_not_a_good_dome_image);
    RUN_TEST(test_it_answers_busy_during_an_upload);
    RUN_TEST(test_going_back_from_a_pending_image_keeps_the_previous_one_proven);
    RUN_TEST(test_the_two_images_cannot_undo_each_other);
    RUN_TEST(test_going_back_twice_before_the_restart_writes_once);
    RUN_TEST(test_after_a_completed_upload_there_is_nothing_to_go_back_to_until_the_restart);
    RUN_TEST(test_it_answers_busy_while_the_proof_writes);
    return UNITY_END();
}
