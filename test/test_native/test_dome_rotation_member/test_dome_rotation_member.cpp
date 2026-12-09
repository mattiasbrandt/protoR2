// =============================================================================
// test/test_native/test_dome_rotation_member/test_dome_rotation_member.cpp
//
// The Dome Rotation Component Member's boot binding (#579): the row a stored
// value binds (src/tasks/dome_rotation_member.cpp). The native build is
// artoo-esp32's, which carries the SyRen 10 beside the Sabertooth since #574:
// the SyRen shares the Sabertooth's wire only with the Sabertooth bound as the
// Foot Drive (#572), and is on the dome pin otherwise (#607).
// =============================================================================
#include <unity.h>

#include "component_registry.h"
#include "dome_rotation_backend.h"
#include "dome_rotation_member.h"
#include "drive_backend.h"  // kHoverboardRegistryId, kSabertoothRegistryId
#include "drive_foot_member.h"  // driveBindFootDriveMember() - the rule reads the Foot Drive

void setUp() {}
void tearDown() {}

// A stored value that names no part boots on the ISDT ESC70's row: the
// family's default, and the start-up rule the Dome Rotation task always ran.
void test_a_value_naming_no_part_binds_the_isdt_esc70() {
    const ComponentPartEntry* esc70 = componentPartById(kIsdtEsc70RegistryId);
    TEST_ASSERT_NOT_NULL(esc70);
    TEST_ASSERT_EQUAL_UINT8(esc70->value,
                            componentCategoryDefaultMember(COMPONENT_CATEGORY_DOME_ROTATION));

    domeRotationBindMember(COMPONENT_MEMBER_NONE, (uint8_t)DomeRotationProtocol::DePacketSerial);

    TEST_ASSERT_EQUAL_PTR(esc70, domeRotationActiveMember().part);
    TEST_ASSERT_EQUAL_PTR(&kDomeRotationBackend, domeRotationActiveMember().profile);
}

// A stored product of another family is refused by the binding: the droid
// boots the ISDT ESC70 rather than nothing.
void test_a_product_that_is_not_a_dome_rotation_one_binds_the_isdt_esc70() {
    const ComponentPartEntry* hoverboard = componentPartById(kHoverboardRegistryId);
    TEST_ASSERT_NOT_NULL(hoverboard);

    domeRotationBindMember(hoverboard->value, (uint8_t)DomeRotationProtocol::DePacketSerial);

    TEST_ASSERT_EQUAL_STRING(kIsdtEsc70RegistryId, domeRotationActiveMember().part->id);
    TEST_ASSERT_EQUAL_PTR(&kDomeRotationBackend, domeRotationActiveMember().profile);
}

// The SyRen 10's binding, by the Foot Drive bound before it and the way it is
// stored as wired (#607): the row each boot runs, and whether that row is the
// one domeRotationBoundIsSyren() answers true for - the SyRen on the drive
// wire, which gets the drive-wire stops, the kill-line hold and the radio-hold
// refusal. Only the shared wire beside the Sabertooth is; a SyRen on the dome
// pin is the R/C pulse's row and false, whichever Foot Drive is bound, and it
// stays the SyRen 10 by name.
void test_the_syren_binds_its_row_by_foot_drive_and_wiring() {
    const ComponentPartEntry* syren = componentPartById(kSyren10RegistryId);
    const ComponentPartEntry* sabertooth = componentPartById(kSabertoothRegistryId);
    const ComponentPartEntry* hoverboard = componentPartById(kHoverboardRegistryId);
    TEST_ASSERT_NOT_NULL(syren);
    TEST_ASSERT_NOT_NULL(sabertooth);
    TEST_ASSERT_NOT_NULL(hoverboard);
    TEST_ASSERT_TRUE(componentPartIsSelectable(*syren));

    const uint8_t shared = (uint8_t)DomeRotationProtocol::DePacketSerial;
    const uint8_t pin = (uint8_t)DomeRotationProtocol::RcPwm;
    const struct {
        const char* name;
        uint8_t feet;
        uint8_t protocol;
        const DomeRotationBackendProfile* row;
        bool onDriveWire;
    } table[] = {
        {"shared wire beside the Sabertooth", sabertooth->value, shared, &kSyren10DomeRotationBackend, true},
        {"dome pin beside the Sabertooth", sabertooth->value, pin, &kSyren10DomePinBackend, false},
        // Stored on the shared wire with nothing to carry it: the boot puts
        // it on the dome pin rather than leaving its power with nobody.
        {"shared wire beside the hoverboard", hoverboard->value, shared, &kSyren10DomePinBackend, false},
        {"dome pin beside the hoverboard", hoverboard->value, pin, &kSyren10DomePinBackend, false},
        // A stored way no row speaks leaves the member's first row, the
        // shared wire, as a droid with no stored way at all has.
        {"unknown way beside the Sabertooth", sabertooth->value, 0xFF, &kSyren10DomeRotationBackend, true},
    };
    for (const auto& row : table) {
        driveBindFootDriveMember(row.feet, (uint8_t)FootDriveProtocol::RcPwm);
        domeRotationBindMember(syren->value, row.protocol);

        TEST_ASSERT_EQUAL_PTR_MESSAGE(syren, domeRotationActiveMember().part, row.name);
        TEST_ASSERT_EQUAL_PTR_MESSAGE(row.row, domeRotationActiveMember().profile, row.name);
        TEST_ASSERT_EQUAL_MESSAGE(row.onDriveWire, domeRotationBoundIsSyren(), row.name);
    }
}

// The SyRen 10 on the dome pin turns the dome exactly as the ISDT ESC70 does:
// the R/C pulse, its pulse Settings and calibration, the neutral pulse as its
// stop (#607). Only its name differs.
void test_the_syren_on_the_dome_pin_is_the_esc70s_pulse_under_its_own_name() {
    TEST_ASSERT_EQUAL_STRING(kSyren10RegistryId, kSyren10DomePinBackend.id);
    TEST_ASSERT_EQUAL_STRING(kDomeRotationBackend.protocol, kSyren10DomePinBackend.protocol);
    TEST_ASSERT_TRUE(kSyren10DomePinBackend.stop == kDomeRotationBackend.stop);
    TEST_ASSERT_TRUE(kSyren10DomePinBackend.shareMapping == kDomeRotationBackend.shareMapping);
    TEST_ASSERT_EQUAL(kDomeRotationBackend.reportsPulse, kSyren10DomePinBackend.reportsPulse);
}

// The ISDT ESC70 has one way of being wired, and ignores the stored one.
void test_the_isdt_esc70_ignores_the_stored_wiring() {
    const ComponentPartEntry* esc70 = componentPartById(kIsdtEsc70RegistryId);
    const ComponentPartEntry* sabertooth = componentPartById(kSabertoothRegistryId);
    TEST_ASSERT_NOT_NULL(esc70);
    TEST_ASSERT_NOT_NULL(sabertooth);
    driveBindFootDriveMember(sabertooth->value, (uint8_t)FootDriveProtocol::RcPwm);

    domeRotationBindMember(esc70->value, (uint8_t)DomeRotationProtocol::DePacketSerial);

    TEST_ASSERT_EQUAL_PTR(esc70, domeRotationActiveMember().part);
    TEST_ASSERT_EQUAL_PTR(&kDomeRotationBackend, domeRotationActiveMember().profile);
    TEST_ASSERT_FALSE(domeRotationBoundIsSyren());
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_a_value_naming_no_part_binds_the_isdt_esc70);
    RUN_TEST(test_a_product_that_is_not_a_dome_rotation_one_binds_the_isdt_esc70);
    RUN_TEST(test_the_syren_binds_its_row_by_foot_drive_and_wiring);
    RUN_TEST(test_the_syren_on_the_dome_pin_is_the_esc70s_pulse_under_its_own_name);
    RUN_TEST(test_the_isdt_esc70_ignores_the_stored_wiring);
    return UNITY_END();
}
