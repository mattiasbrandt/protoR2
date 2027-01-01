// =============================================================================
// astropixels/src/settings/keys.h
//
// The dome's settings key table: one row for every key the dome keeps in NVS,
// with its namespace, its type, the slice that owns it, and whether a backup
// exports it or never does. The store code names a key only through the
// constants below, so the table is the list of what is stored. The backup
// slices read it to prove they are complete, and every later store adds its
// rows here.
//
// The previous dome firmware's namespaces (`astro`, `panels`, `holos`,
// `dome_status`, `dome_layout`) are never reused: a dome updated from it
// still holds their keys, in their old meanings.
//
// Every key of apx_net is `never`: a restore never changes the network the
// page is on, and the body address decides which sender counts as the linked
// body, a right a backup file must not hand out.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

enum class DomeKeyType : uint8_t { kU8, kU32, kString };

enum class DomeKeyExport : uint8_t { kExport, kNever };

struct DomeSettingsKey {
    const char* ns;   // at most 15 characters, the NVS limit
    const char* key;  // at most 15 characters
    DomeKeyType type;
    const char* owner;  // the slice that owns it, as the plan numbers them
    DomeKeyExport exported;
};

// The dome's network (astropixels/src/net/).
constexpr char kApxNetNamespace[] = "apx_net";
constexpr char kApxNetKeySchema[] = "schema";          // u8, the layout of this namespace
constexpr char kApxNetKeyMode[] = "mode";              // u8, DomeWifiMode
constexpr char kApxNetKeySsid[] = "ssid";              // string, the network the dome joins
constexpr char kApxNetKeyPassword[] = "password";      // string, that network's password
constexpr char kApxNetKeyApPassword[] = "apPassword";  // string, its own network's; absent is the default
constexpr char kApxNetKeyBodyIp[] = "bodyIp";          // u32, the manual body address; 0 is none
constexpr char kApxNetKeyRecoveryCount[] = "recoverN"; // u8, the recovery gesture's power-on count

// The apx_net layout this firmware writes.
constexpr uint8_t kApxNetSchema = 1;

extern const DomeSettingsKey kDomeSettingsKeys[];
extern const size_t kDomeSettingsKeyCount;

// The row for ns and key, or null.
const DomeSettingsKey* domeSettingsKeyFind(const char* ns, const char* key);

// Whether a key of apx_net is cleared when the namespace holds a layout this
// firmware did not write: every setting, so none is read in a meaning it was
// not written in. The schema is written after, and the recovery gesture's count
// is kept, so three power cycles still reach recovery across an update.
bool domeSettingsKeyClearedOnNewLayout(const DomeSettingsKey& row);
