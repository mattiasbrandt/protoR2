// =============================================================================
// test/test_native/test_dome_rotation_member/test_dome_rotation_member.cpp
//
// The Dome Rotation Component Member's boot binding (#579): the row a stored
// value binds (src/tasks/dome_rotation_member.cpp). The ISDT ESC70 is the only
// Dome Rotation product any image carries, so the bound row is the one the
// Dome Rotation task always ran on.
// =============================================================================
#include <unity.h>

#include "component_registry.h"
#include "dome_rotation_backend.h"
#include "dome_rotation_member.h"
#include "drive_backend.h"  // kHoverboardRegistryId - a product of another family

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

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_a_value_naming_no_part_binds_the_isdt_esc70);
    RUN_TEST(test_a_product_that_is_not_a_dome_rotation_one_binds_the_isdt_esc70);
    return UNITY_END();
}
