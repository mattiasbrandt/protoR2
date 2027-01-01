// =============================================================================
// test/test_native/test_dome_boot_release/test_dome_boot_release.cpp
//
// The dome's start-up release (astropixels/src/servo/boot_release.h): every
// listed PCA9685 is told to let go before any other I2C write, 0x70 is never
// written, the three sources join with each address once, and a controller
// that does not answer is logged without stopping the boot.
// =============================================================================
#include <unity.h>

#include <string.h>

#include "../../../astropixels/src/servo/boot_release.h"
#include "log_buffer.h"
#include "log_buffer_test_hooks.h"
#include "pca9685_regs.h"

namespace {

struct Write {
    uint8_t address;
    uint8_t reg;
    uint8_t value;
};

Write g_writes[128];
size_t g_writeCount = 0;
uint8_t g_silent[8];
size_t g_silentCount = 0;

bool recordWrite(uint8_t address, uint8_t reg, uint8_t value) {
    g_writes[g_writeCount++] = {address, reg, value};
    for (size_t i = 0; i < g_silentCount; i++) {
        if (g_silent[i] == address) {
            return false;
        }
    }
    return true;
}

bool logHas(const char* text) {
    char all[LOG_RING_MAX_LINES * LOG_LINE_MAX + 1];
    logBufferCopy(&g_test_log_sink_buffer, all, sizeof(all));
    return strstr(all, text) != nullptr;
}

size_t releaseDefaults() {
    DomeReleaseEntry list[kDomeReleaseListMax];
    const size_t count = domeBootReleaseList(kDomeDefaultControllers, kDomeDefaultControllerCount,
                                             nullptr, 0, nullptr, 0, list, kDomeReleaseListMax);
    return domeBootRelease(list, count, recordWrite);
}

}  // namespace

void setUp(void) {
    g_writeCount = 0;
    g_silentCount = 0;
    logBufferInit(&g_test_log_sink_buffer, g_test_log_sink_storage, LOG_RING_MAX_LINES);
}

void tearDown(void) {
}

void test_each_default_controller_is_released_first(void) {
    TEST_ASSERT_EQUAL_UINT(2, releaseDefaults());
    TEST_ASSERT_EQUAL_UINT(2, g_writeCount);
    TEST_ASSERT_EQUAL_HEX8(0x40, g_writes[0].address);
    TEST_ASSERT_EQUAL_HEX8(0x41, g_writes[1].address);
    for (size_t i = 0; i < g_writeCount; i++) {
        TEST_ASSERT_EQUAL_HEX8(0xFD, g_writes[i].reg);
        TEST_ASSERT_EQUAL_HEX8(0x10, g_writes[i].value);
    }
    TEST_ASSERT_TRUE(logHas("[I][Servos] \"Controller 1\" (PCA9685 at 0x40): outputs released"));
    TEST_ASSERT_TRUE(logHas("[I][Servos] \"Controller 2\" (PCA9685 at 0x41): outputs released"));
}

void test_an_empty_list_writes_and_reports_nothing(void) {
    DomeReleaseEntry list[kDomeReleaseListMax];
    const size_t count =
        domeBootReleaseList(nullptr, 0, nullptr, 0, nullptr, 0, list, kDomeReleaseListMax);
    TEST_ASSERT_EQUAL_UINT(0, count);
    TEST_ASSERT_EQUAL_UINT(0, domeBootRelease(list, count, recordWrite));
    TEST_ASSERT_EQUAL_UINT(0, g_writeCount);
    TEST_ASSERT_EQUAL_UINT(0, g_test_log_sink_buffer.totalWritten);
}

void test_three_sources_join_with_each_address_once(void) {
    const DomeServoController stored[] = {{"Panels", 0x41}, {"Holos", 0x43}};
    const uint8_t everFitted[] = {0x40, 0x43, 0x45};
    DomeReleaseEntry list[kDomeReleaseListMax];
    const size_t count = domeBootReleaseList(kDomeDefaultControllers, kDomeDefaultControllerCount,
                                             stored, 2, everFitted, 3, list, kDomeReleaseListMax);
    TEST_ASSERT_EQUAL_UINT(4, count);
    const uint8_t expected[] = {0x40, 0x41, 0x43, 0x45};
    for (size_t i = 0; i < count; i++) {
        TEST_ASSERT_EQUAL_HEX8(expected[i], list[i].address);
    }
    // The first list to name an address gives its name; one only ever stored
    // has none.
    TEST_ASSERT_EQUAL_STRING("Controller 2", list[1].name);
    TEST_ASSERT_EQUAL_STRING("Holos", list[2].name);
    TEST_ASSERT_NULL(list[3].name);

    TEST_ASSERT_EQUAL_UINT(4, domeBootRelease(list, count, recordWrite));
    TEST_ASSERT_EQUAL_UINT(4, g_writeCount);
}

void test_led_all_call_is_never_written(void) {
    const DomeServoController stored[] = {{"All call", 0x70}, {"Sub 1", 0x71}};
    const uint8_t everFitted[] = {0x70, 0x73};
    DomeReleaseEntry list[kDomeReleaseListMax];
    const size_t count = domeBootReleaseList(kDomeDefaultControllers, kDomeDefaultControllerCount,
                                             stored, 2, everFitted, 2, list, kDomeReleaseListMax);
    const DomeReleaseEntry forced[] = {{"Forced", 0x70}};
    domeBootRelease(list, count, recordWrite);
    domeBootRelease(forced, 1, recordWrite);
    for (size_t i = 0; i < g_writeCount; i++) {
        TEST_ASSERT_FALSE(g_writes[i].address >= 0x70 && g_writes[i].address <= 0x73);
    }
    TEST_ASSERT_EQUAL_UINT(2, g_writeCount);
}

void test_a_silent_controller_is_logged_and_the_boot_goes_on(void) {
    g_silent[g_silentCount++] = 0x40;
    TEST_ASSERT_EQUAL_UINT(1, releaseDefaults());
    TEST_ASSERT_EQUAL_UINT(2, g_writeCount);
    TEST_ASSERT_TRUE(logHas(
        "[W][Servos] \"Controller 1\" (PCA9685 at 0x40): not answering. Check its power and cable."));
    TEST_ASSERT_TRUE(logHas("[I][Servos] \"Controller 2\" (PCA9685 at 0x41): outputs released"));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_each_default_controller_is_released_first);
    RUN_TEST(test_an_empty_list_writes_and_reports_nothing);
    RUN_TEST(test_three_sources_join_with_each_address_once);
    RUN_TEST(test_led_all_call_is_never_written);
    RUN_TEST(test_a_silent_controller_is_logged_and_the_boot_goes_on);
    return UNITY_END();
}
