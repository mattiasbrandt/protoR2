// =============================================================================
// astropixels/src/settings/keys.cpp
//
// The dome's settings key table (keys.h).
// =============================================================================

#include "keys.h"

#include <string.h>

const DomeSettingsKey kDomeSettingsKeys[] = {
    {kApxNetNamespace, kApxNetKeySchema, DomeKeyType::kU8, "1c1", DomeKeyExport::kNever},
    {kApxNetNamespace, kApxNetKeyMode, DomeKeyType::kU8, "1c1", DomeKeyExport::kNever},
    {kApxNetNamespace, kApxNetKeySsid, DomeKeyType::kString, "1c1", DomeKeyExport::kNever},
    {kApxNetNamespace, kApxNetKeyPassword, DomeKeyType::kString, "1c1", DomeKeyExport::kNever},
    {kApxNetNamespace, kApxNetKeyApPassword, DomeKeyType::kString, "1c1", DomeKeyExport::kNever},
    {kApxNetNamespace, kApxNetKeyBodyIp, DomeKeyType::kU32, "1c1", DomeKeyExport::kNever},
    {kApxNetNamespace, kApxNetKeyRecoveryCount, DomeKeyType::kU8, "1c1", DomeKeyExport::kNever},
};

const size_t kDomeSettingsKeyCount = sizeof(kDomeSettingsKeys) / sizeof(kDomeSettingsKeys[0]);

bool domeSettingsKeyClearedOnNewLayout(const DomeSettingsKey& row) {
    return strcmp(row.ns, kApxNetNamespace) == 0 && strcmp(row.key, kApxNetKeySchema) != 0 &&
           strcmp(row.key, kApxNetKeyRecoveryCount) != 0;
}

const DomeSettingsKey* domeSettingsKeyFind(const char* ns, const char* key) {
    if (ns == nullptr || key == nullptr) {
        return nullptr;
    }
    for (size_t i = 0; i < kDomeSettingsKeyCount; i++) {
        if (strcmp(kDomeSettingsKeys[i].ns, ns) == 0 && strcmp(kDomeSettingsKeys[i].key, key) == 0) {
            return &kDomeSettingsKeys[i];
        }
    }
    return nullptr;
}
