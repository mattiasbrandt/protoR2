// =============================================================================
// test/test_native/test_dome_rotation_member/test_dome_rotation_member.cpp
//
// The Dome Rotation Component Member's boot binding (#579): the row a stored
// value binds (src/tasks/dome_rotation_member.cpp). The native build is
// artoo-esp32's, which carries the SyRen 10 beside the Sabertooth since #574:
// the SyRen shares the Sabertooth's wire only with the Sabertooth bound as the
// Foot Drive (#572) at a baud the SyRen hears (#585, #612), and is on the dome
// pin otherwise (#607).
// =============================================================================
#include <unity.h>

#include "component_registry.h"
#include "dome_rotation_backend.h"
#include "dome_rotation_member.h"
#include "drive_backend.h"  // kHoverboardRegistryId, kSabertoothRegistryId
#include "drive_foot_member.h"  // driveBindFootDriveMember() - the rule reads the Foot Drive
#include "sabertooth_baud.h"   // kSabertoothBauds - the stored index the rule reads

void setUp() {}
void tearDown() {}

// A stored value that names no part boots on the ISDT ESC70's row: the
// family's default, and the start-up rule the Dome Rotation task always ran.
void test_a_value_naming_no_part_binds_the_isdt_esc70() {
    const ComponentPartEntry* esc70 = componentPartById(kIsdtEsc70RegistryId);
    TEST_ASSERT_NOT_NULL(esc70);
    TEST_ASSERT_EQUAL_UINT8(esc70->value,
                            componentCategoryDefaultMember(COMPONENT_CATEGORY_DOME_ROTATION));

    domeRotationBindMember(COMPONENT_MEMBER_NONE, (uint8_t)DomeRotationProtocol::DePacketSerial,
                           kSabertoothBaudDefault);

    TEST_ASSERT_EQUAL_PTR(esc70, domeRotationActiveMember().part);
    TEST_ASSERT_EQUAL_PTR(&kDomeRotationBackend, domeRotationActiveMember().profile);
}

// A stored product of another family is refused by the binding: the droid
// boots the ISDT ESC70 rather than nothing.
void test_a_product_that_is_not_a_dome_rotation_one_binds_the_isdt_esc70() {
    const ComponentPartEntry* hoverboard = componentPartById(kHoverboardRegistryId);
    TEST_ASSERT_NOT_NULL(hoverboard);

    domeRotationBindMember(hoverboard->value, (uint8_t)DomeRotationProtocol::DePacketSerial,
                           kSabertoothBaudDefault);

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
    const uint8_t at9600 = 0;
    const uint8_t at38400 = 2;
    const uint8_t at115200 = 3;
    TEST_ASSERT_EQUAL_UINT32(38400, kSabertoothBauds[at38400]);
    TEST_ASSERT_EQUAL_UINT32(115200, kSabertoothBauds[at115200]);
    const struct {
        const char* name;
        uint8_t feet;
        uint8_t protocol;
        uint8_t baud;
        const DomeRotationBackendProfile* row;
        bool onDriveWire;
    } table[] = {
        {"shared wire beside the Sabertooth", sabertooth->value, shared, at9600, &kSyren10DomeRotationBackend, true},
        {"shared wire beside the Sabertooth at 38400", sabertooth->value, shared, at38400, &kSyren10DomeRotationBackend, true},
        {"dome pin beside the Sabertooth", sabertooth->value, pin, at9600, &kSyren10DomePinBackend, false},
        // Stored on the shared wire with nothing to carry it: the boot puts
        // it on the dome pin rather than leaving its power with nobody.
        {"shared wire beside the hoverboard", hoverboard->value, shared, at9600, &kSyren10DomePinBackend, false},
        {"dome pin beside the hoverboard", hoverboard->value, pin, at9600, &kSyren10DomePinBackend, false},
        // Stored on the shared wire faster than a SyRen hears (#585): it
        // would never baud, so the boot puts it on the dome pin too (#612).
        {"shared wire beside the Sabertooth at 115200", sabertooth->value, shared, at115200, &kSyren10DomePinBackend, false},
        {"dome pin beside the Sabertooth at 115200", sabertooth->value, pin, at115200, &kSyren10DomePinBackend, false},
        // A stored way no row speaks leaves the member's first row, the
        // shared wire, as a droid with no stored way at all has, and is
        // judged as the shared wire.
        {"unknown way beside the Sabertooth", sabertooth->value, 0xFF, at9600, &kSyren10DomeRotationBackend, true},
        {"unknown way beside the hoverboard", hoverboard->value, 0xFF, at9600, &kSyren10DomePinBackend, false},
        {"unknown way beside the Sabertooth at 115200", sabertooth->value, 0xFF, at115200, &kSyren10DomePinBackend, false},
    };
    for (const auto& row : table) {
        driveBindFootDriveMember(row.feet, (uint8_t)FootDriveProtocol::RcPwm);
        domeRotationBindMember(syren->value, row.protocol, row.baud);

        TEST_ASSERT_EQUAL_PTR_MESSAGE(syren, domeRotationActiveMember().part, row.name);
        TEST_ASSERT_EQUAL_PTR_MESSAGE(row.row, domeRotationActiveMember().profile, row.name);
        TEST_ASSERT_EQUAL_MESSAGE(row.onDriveWire, domeRotationBoundIsSyren(), row.name);
    }
}

// The one rule for a SyRen 10 on the Sabertooth's wire (#612), which both the
// boot and the config door ask: the pair needs the Sabertooth as the Foot
// Drive, and then a Sabertooth baud the SyRen hears. A SyRen on the dome pin,
// and any other Dome Rotation product, is never judged.
void test_the_syren_shared_wire_rule() {
    const uint8_t shared = (uint8_t)DomeRotationProtocol::DePacketSerial;
    const uint8_t pin = (uint8_t)DomeRotationProtocol::RcPwm;
    const struct {
        const char* name;
        const char* dome;
        uint8_t protocol;
        const char* feet;
        uint8_t baud;
        SyrenSharedWire verdict;
    } table[] = {
        {"9600", kSyren10RegistryId, shared, kSabertoothRegistryId, 0, SyrenSharedWire::Ok},
        {"19200", kSyren10RegistryId, shared, kSabertoothRegistryId, 1, SyrenSharedWire::Ok},
        {"38400", kSyren10RegistryId, shared, kSabertoothRegistryId, 2, SyrenSharedWire::Ok},
        {"115200", kSyren10RegistryId, shared, kSabertoothRegistryId, 3, SyrenSharedWire::BaudTooFast},
        // A stored index past the list opens at the default 9600, as
        // DriveTask opens the UART (sabertoothBaudRate()).
        {"index past the list", kSyren10RegistryId, shared, kSabertoothRegistryId, 0xFF, SyrenSharedWire::Ok},
        {"hoverboard", kSyren10RegistryId, shared, kHoverboardRegistryId, 0, SyrenSharedWire::NoSabertooth},
        // No Sabertooth is judged before the rate.
        {"hoverboard at 115200", kSyren10RegistryId, shared, kHoverboardRegistryId, 3, SyrenSharedWire::NoSabertooth},
        {"no Foot Drive", kSyren10RegistryId, shared, nullptr, 0, SyrenSharedWire::NoSabertooth},
        {"unknown way at 115200", kSyren10RegistryId, 0xFF, kSabertoothRegistryId, 3, SyrenSharedWire::BaudTooFast},
        {"unknown way beside the hoverboard", kSyren10RegistryId, 0xFF, kHoverboardRegistryId, 0, SyrenSharedWire::NoSabertooth},
        {"dome pin beside the hoverboard at 115200", kSyren10RegistryId, pin, kHoverboardRegistryId, 3, SyrenSharedWire::Ok},
        {"ISDT ESC70 beside the hoverboard at 115200", kIsdtEsc70RegistryId, shared, kHoverboardRegistryId, 3, SyrenSharedWire::Ok},
        {"no Dome Rotation product", nullptr, shared, kHoverboardRegistryId, 3, SyrenSharedWire::Ok},
    };
    for (const auto& row : table) {
        TEST_ASSERT_EQUAL_MESSAGE((int)row.verdict,
                                  (int)syrenSharedWireVerdict(row.dome, row.protocol, row.feet, row.baud),
                                  row.name);
    }
    TEST_ASSERT_EQUAL_UINT32(38400, kSyren10FastestBaud);
}

// The ISDT ESC70 has one way of being wired, and ignores the stored one.
void test_the_isdt_esc70_ignores_the_stored_wiring() {
    const ComponentPartEntry* esc70 = componentPartById(kIsdtEsc70RegistryId);
    const ComponentPartEntry* sabertooth = componentPartById(kSabertoothRegistryId);
    TEST_ASSERT_NOT_NULL(esc70);
    TEST_ASSERT_NOT_NULL(sabertooth);
    driveBindFootDriveMember(sabertooth->value, (uint8_t)FootDriveProtocol::RcPwm);

    for (uint8_t wiring : {(uint8_t)DomeRotationProtocol::DePacketSerial,
                           (uint8_t)DomeRotationProtocol::RcPwm}) {
        domeRotationBindMember(esc70->value, wiring, kSabertoothBaudDefault);

        TEST_ASSERT_EQUAL_PTR(esc70, domeRotationActiveMember().part);
        TEST_ASSERT_EQUAL_PTR(&kDomeRotationBackend, domeRotationActiveMember().profile);
        TEST_ASSERT_FALSE(domeRotationBoundIsSyren());
    }
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_a_value_naming_no_part_binds_the_isdt_esc70);
    RUN_TEST(test_a_product_that_is_not_a_dome_rotation_one_binds_the_isdt_esc70);
    RUN_TEST(test_the_syren_binds_its_row_by_foot_drive_and_wiring);
    RUN_TEST(test_the_isdt_esc70_ignores_the_stored_wiring);
    RUN_TEST(test_the_syren_shared_wire_rule);
    return UNITY_END();
}
