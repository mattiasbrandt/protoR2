// =============================================================================
// test/test_native/test_dome_rotation_member/test_dome_rotation_member.cpp
//
// The Dome Rotation Component Member's boot binding (#579): the row a stored
// value binds (src/tasks/dome_rotation_member.cpp). The native build is
// artoo-esp32's, which carries the SyRen 10 beside the Sabertooth since #574:
// the SyRen binds only with the Sabertooth bound as the Foot Drive (#572).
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

    domeRotationBindMember(COMPONENT_MEMBER_NONE);

    TEST_ASSERT_EQUAL_PTR(esc70, domeRotationActiveMember().part);
    TEST_ASSERT_EQUAL_PTR(&kDomeRotationBackend, domeRotationActiveMember().profile);
}

// A stored product of another family is refused by the binding: the droid
// boots the ISDT ESC70 rather than nothing.
void test_a_product_that_is_not_a_dome_rotation_one_binds_the_isdt_esc70() {
    const ComponentPartEntry* hoverboard = componentPartById(kHoverboardRegistryId);
    TEST_ASSERT_NOT_NULL(hoverboard);

    domeRotationBindMember(hoverboard->value);

    TEST_ASSERT_EQUAL_STRING(kIsdtEsc70RegistryId, domeRotationActiveMember().part->id);
    TEST_ASSERT_EQUAL_PTR(&kDomeRotationBackend, domeRotationActiveMember().profile);
}

// The SyRen 10 on packet serial, stored beside the Sabertooth, binds its own
// row: DriveTask's Sabertooth backend carries its packet (#572, #577).
void test_a_stored_syren_beside_the_sabertooth_binds_the_syren() {
    const ComponentPartEntry* syren = componentPartById(kSyren10RegistryId);
    const ComponentPartEntry* sabertooth = componentPartById(kSabertoothRegistryId);
    TEST_ASSERT_NOT_NULL(syren);
    TEST_ASSERT_NOT_NULL(sabertooth);
    TEST_ASSERT_TRUE(componentPartIsSelectable(*syren));

    driveBindFootDriveMember(sabertooth->value, (uint8_t)FootDriveProtocol::RcPwm);
    domeRotationBindMember(syren->value);

    TEST_ASSERT_EQUAL_PTR(syren, domeRotationActiveMember().part);
    TEST_ASSERT_EQUAL_PTR(&kSyren10DomeRotationBackend, domeRotationActiveMember().profile);
}

// A SyRen 10 stored without the Sabertooth as the Foot Drive is refused at
// boot: nothing would carry its packet, so the dome runs the ISDT ESC70's R/C
// pulse on the DOME header, which a SyRen in R/C mode answers.
void test_a_stored_syren_without_the_sabertooth_binds_the_isdt_esc70() {
    const ComponentPartEntry* syren = componentPartById(kSyren10RegistryId);
    const ComponentPartEntry* hoverboard = componentPartById(kHoverboardRegistryId);
    TEST_ASSERT_NOT_NULL(syren);
    TEST_ASSERT_NOT_NULL(hoverboard);

    driveBindFootDriveMember(hoverboard->value, (uint8_t)FootDriveProtocol::RcPwm);
    domeRotationBindMember(syren->value);

    TEST_ASSERT_EQUAL_STRING(kIsdtEsc70RegistryId, domeRotationActiveMember().part->id);
    TEST_ASSERT_EQUAL_PTR(&kDomeRotationBackend, domeRotationActiveMember().profile);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_a_value_naming_no_part_binds_the_isdt_esc70);
    RUN_TEST(test_a_product_that_is_not_a_dome_rotation_one_binds_the_isdt_esc70);
    RUN_TEST(test_a_stored_syren_beside_the_sabertooth_binds_the_syren);
    RUN_TEST(test_a_stored_syren_without_the_sabertooth_binds_the_isdt_esc70);
    return UNITY_END();
}
