// =============================================================================
// test/test_native/test_dome_settings_keys/test_dome_settings_keys.cpp
//
// The dome's settings key table (astropixels/src/settings/keys.h): one row per
// stored key, no namespace the previous dome firmware used, every name inside
// the NVS limit, and every key of apx_net never exported, so a restore never
// changes the network the page is on.
// =============================================================================
#include <unity.h>

#include <string.h>

#include "../../../astropixels/src/settings/keys.h"

void setUp(void) {
}

void tearDown(void) {
}

void test_every_key_is_in_exactly_one_row(void) {
    TEST_ASSERT_TRUE(kDomeSettingsKeyCount > 0);
    for (size_t i = 0; i < kDomeSettingsKeyCount; i++) {
        for (size_t j = i + 1; j < kDomeSettingsKeyCount; j++) {
            const bool same = strcmp(kDomeSettingsKeys[i].ns, kDomeSettingsKeys[j].ns) == 0 &&
                              strcmp(kDomeSettingsKeys[i].key, kDomeSettingsKeys[j].key) == 0;
            TEST_ASSERT_FALSE_MESSAGE(same, kDomeSettingsKeys[i].key);
        }
    }
}

void test_no_row_reuses_a_namespace_of_the_previous_firmware(void) {
    const char* retired[] = {"astro", "panels", "holos", "dome_status", "dome_layout"};
    for (size_t i = 0; i < kDomeSettingsKeyCount; i++) {
        for (const char* old : retired) {
            TEST_ASSERT_FALSE_MESSAGE(strcmp(kDomeSettingsKeys[i].ns, old) == 0, old);
        }
    }
}

void test_every_name_fits_the_nvs_limit_and_names_its_owner(void) {
    // NVS_KEY_NAME_MAX_SIZE is 16 with its terminator, for a namespace too.
    for (size_t i = 0; i < kDomeSettingsKeyCount; i++) {
        TEST_ASSERT_TRUE_MESSAGE(strlen(kDomeSettingsKeys[i].ns) >= 1, kDomeSettingsKeys[i].key);
        TEST_ASSERT_TRUE_MESSAGE(strlen(kDomeSettingsKeys[i].ns) <= 15, kDomeSettingsKeys[i].ns);
        TEST_ASSERT_TRUE_MESSAGE(strlen(kDomeSettingsKeys[i].key) >= 1, kDomeSettingsKeys[i].ns);
        TEST_ASSERT_TRUE_MESSAGE(strlen(kDomeSettingsKeys[i].key) <= 15, kDomeSettingsKeys[i].key);
        TEST_ASSERT_NOT_NULL(kDomeSettingsKeys[i].owner);
        TEST_ASSERT_TRUE(kDomeSettingsKeys[i].owner[0] != '\0');
    }
}

void test_every_key_of_the_network_namespace_is_never_exported(void) {
    size_t netKeys = 0;
    for (size_t i = 0; i < kDomeSettingsKeyCount; i++) {
        if (strcmp(kDomeSettingsKeys[i].ns, kApxNetNamespace) != 0) {
            continue;
        }
        netKeys++;
        TEST_ASSERT_EQUAL_INT_MESSAGE((int)DomeKeyExport::kNever, (int)kDomeSettingsKeys[i].exported,
                                      kDomeSettingsKeys[i].key);
    }
    // The schema, mode, ssid, password, apPassword, bodyIp and the recovery
    // gesture's count.
    TEST_ASSERT_EQUAL_UINT(7, netKeys);
}

void test_the_store_names_are_the_table_rows(void) {
    const char* netKeys[] = {kApxNetKeySchema,   kApxNetKeyMode,   kApxNetKeySsid,
                             kApxNetKeyPassword, kApxNetKeyApPassword, kApxNetKeyBodyIp,
                             kApxNetKeyRecoveryCount};
    for (const char* key : netKeys) {
        const DomeSettingsKey* row = domeSettingsKeyFind(kApxNetNamespace, key);
        TEST_ASSERT_NOT_NULL_MESSAGE(row, key);
        TEST_ASSERT_EQUAL_STRING(key, row->key);
    }
    TEST_ASSERT_NULL(domeSettingsKeyFind(kApxNetNamespace, "pass"));
    TEST_ASSERT_NULL(domeSettingsKeyFind("astro", kApxNetKeySsid));
}

void test_an_unknown_layout_clears_every_setting_but_the_recovery_count(void) {
    size_t cleared = 0;
    for (size_t i = 0; i < kDomeSettingsKeyCount; i++) {
        const DomeSettingsKey& row = kDomeSettingsKeys[i];
        const bool kept = strcmp(row.key, kApxNetKeySchema) == 0 || strcmp(row.key, kApxNetKeyRecoveryCount) == 0;
        TEST_ASSERT_EQUAL_MESSAGE(!kept, domeSettingsKeyClearedOnNewLayout(row), row.key);
        cleared += domeSettingsKeyClearedOnNewLayout(row) ? 1 : 0;
    }
    TEST_ASSERT_EQUAL_UINT(5, cleared);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_every_key_is_in_exactly_one_row);
    RUN_TEST(test_no_row_reuses_a_namespace_of_the_previous_firmware);
    RUN_TEST(test_every_name_fits_the_nvs_limit_and_names_its_owner);
    RUN_TEST(test_every_key_of_the_network_namespace_is_never_exported);
    RUN_TEST(test_the_store_names_are_the_table_rows);
    RUN_TEST(test_an_unknown_layout_clears_every_setting_but_the_recovery_count);
    return UNITY_END();
}
