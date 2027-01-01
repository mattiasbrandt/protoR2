// =============================================================================
// src/config_store.cpp
//
// Config schema module implementation  --  centralized NVS load/save and validation.
// =============================================================================

#include "config_store.h"
#include "config_cache.h"

#include "audio_dollar_parser.h"
#include "board_output_enabled.h"  // boardOutputIsWired(), boardOutputTickFollowsParts() - the wired ticks
#include "config.h"
#include "config_serializer.h"
#include "config_settings.h"  // every Setting's default
#include "config_nvsio.h"
#include "config_records.h"  // every Record's load and save
#include "config_write_window_check.h"  // every config writer below checks it runs in a Write Window
#include "drive_speed_preset.h"  // speedPresetValueForId() - configCacheSelectSpeedPreset()
#include "console_config_fields.h"  // kComponentToggleFields[] - Active Component Toggle snapshot
#include "logging.h"
#include "output_wire.h"  // outputWireReleaseAfterMs() - the release a light never has
#include "rc_action_dispatcher.h"  // RcAudioCategorySnapshot - configCacheReadRcActionContext()
#include "rc_map_store.h"  // the RC Map's places: defaults, the label carry, the axis pick
#include "rc_mapping.h"
#include "sabertooth_baud.h"  // sabertoothBaudRate() - configCacheSabertoothBaud()
#include "sequence_bulk_centre.h"  // sequenceCadenceFloorInUse() - configCacheCadenceFloorMs()
#include "servo_legacy_field_sets.h"  // the NVS keys the fixed sets left behind

#include <cstring>

// IPAddress.h is only available in Arduino/ESP-IDF environments, not native tests
#ifdef ARDUINO
#include <IPAddress.h>
#endif

namespace {

// Schema 2 -> 3 migration: component toggle identity rename (ADR 0033)
// Migrates old NVS keys to new keys, then deletes the old keys. An old key
// stays when its new key did not land. Returns false when any write or
// removal failed, so the caller leaves the schema stamp for the next boot.
bool migrateSchema2To3(Preferences& prefs) {
    bool ok = true;
    struct KeyMap {
        const char* oldKey;
        const char* newKey;
    };

    static const KeyMap componentToggleMigrations[] = {
        {"en_s1", "en_drive"},
        {"en_dome", "en_dome_esc"},
        {"en_s3", "en_r2link"},
        {"en_s2", "en_audio"},
    };

    static const KeyMap rcAudioMigrations[] = {
        {"rcp_snd", "rcp_aud"},
        {"rcs_snd", "rcs_aud"},
        {"rc_sound", "rc_aud"},
    };

    // Migrate boolean component toggles
    for (size_t i = 0; i < sizeof(componentToggleMigrations) / sizeof(componentToggleMigrations[0]); ++i) {
        const char* oldKey = componentToggleMigrations[i].oldKey;
        const char* newKey = componentToggleMigrations[i].newKey;
        if (prefs.isKey(oldKey)) {
            bool value = prefs.getBool(oldKey, false);
            ok = prefs.putBool(newKey, value) > 0 && prefs.remove(oldKey) && ok;
        }
    }

    // Migrate RC audio bindings (string format)
    for (size_t i = 0; i < sizeof(rcAudioMigrations) / sizeof(rcAudioMigrations[0]); ++i) {
        const char* oldKey = rcAudioMigrations[i].oldKey;
        const char* newKey = rcAudioMigrations[i].newKey;
        if (prefs.isKey(oldKey)) {
            String value = prefs.getString(oldKey, "");
            bool written = value.length() == 0 || prefs.putString(newKey, value.c_str()) > 0;
            ok = written && prefs.remove(oldKey) && ok;
        }
    }
    return ok;
}

// Schema 3 -> 4 migration: the Dome Rotation rename (#504). Each Dome Rotation
// Setting's old key is carried to the key its declaration now names
// (src/config_settings.cpp), in the declaration's own storage type: a value read
// through the wrong type reads as the default, and the carry would then store
// that default. Same rule as 2 -> 3: an old key stays when its new key did not
// land, and false leaves the schema stamp for the next boot. dome_min and
// dome_max were saved and never read, so they are removed and not carried.
bool migrateSchema3To4(Preferences& prefs) {
    struct KeyMap {
        const char* oldKey;
        const char* newKey;
    };
    static const KeyMap domeRotationMigrations[] = {
        {"en_dome_esc", "en_dome_rot"},     {"dome_neu", "drot_neu"},
        {"dome_minp", "drot_minp"},         {"dome_maxp", "drot_maxp"},
        {"dome_pct", "drot_pct"},           {"dome_rnd_en", "drot_rnd_en"},
        {"dome_rnd_spd", "drot_rnd_spd"},   {"dome_rnd_pmin", "drot_rnd_pmin"},
        {"dome_rnd_pmax", "drot_rnd_pmax"}, {"dome_rnd_ms", "drot_rnd_ms"},
        {"dome_turn_ms", "drot_turn_ms"},   {"dome_turn_pct", "drot_turn_pct"},
        {"dome_turn_dir", "drot_turn_dir"},
    };
    static const char* const domeRemovedKeys[] = {"dome_min", "dome_max"};

    PrefsReader reader(prefs);
    PrefsWriter writer(prefs);
    bool ok = true;
    for (const KeyMap& map : domeRotationMigrations) {
        if (!prefs.isKey(map.oldKey)) {
            continue;
        }
        const ConfigSetting* setting = nullptr;
        for (size_t i = 0; i < configSettingCount() && setting == nullptr; ++i) {
            if (strcmp(configSettingAt(i).nvsKey, map.newKey) == 0) {
                setting = &configSettingAt(i);
            }
        }
        bool written = false;
        if (setting != nullptr) {
            // A typed read that fails answers its fallback, and that is what
            // gets carried: so the fallback is the declaration's default, what
            // the loader would have produced from the old key. A 0 would carry
            // as a neutral pulse of 1000 us after the load's repair, which
            // passes the order check and is full reverse.
            const int32_t def = setting->def;
            switch (setting->storage) {
                case SettingStorage::Bool:
                    written = writer.writeBool(map.newKey, reader.readBool(map.oldKey, def != 0));
                    break;
                case SettingStorage::U8:
                    written = writer.writeU8(map.newKey, reader.readU8(map.oldKey, (uint8_t)def));
                    break;
                case SettingStorage::U16:
                    written = writer.writeU16(map.newKey, reader.readU16(map.oldKey, (uint16_t)def));
                    break;
                case SettingStorage::I16:
                    written = writer.writeI16(map.newKey, reader.readI16(map.oldKey, (int16_t)def));
                    break;
                case SettingStorage::U32:
                    written = writer.writeU32(map.newKey, reader.readU32(map.oldKey, (uint32_t)def));
                    break;
                case SettingStorage::Text:
                    // No Text Setting is in the table; an empty default is
                    // every Text declaration's (include/config_settings.h).
                    written = writer.writeStr(map.newKey, reader.readStr(map.oldKey, "").c_str());
                    break;
            }
        } else {
            // A key in this table that no declaration names: the table and
            // src/config_settings.cpp disagree. The old key stays, unread.
            PA_LOG_WARN("config", "schema 4 carry: no Setting is stored under %s", map.newKey);
        }
        ok = written && prefs.remove(map.oldKey) && ok;
    }
    for (const char* key : domeRemovedKeys) {
        if (prefs.isKey(key)) {
            ok = prefs.remove(key) && ok;
        }
    }
    return ok;
}

// The one-time carry of #389 (rcCarrySingleSbusCh2TriggerLabels()), written
// back place by place under the place table's keys (include/rc_map_store.h),
// then the marker. Through a handle of its own opened for writing:
// configLoad()'s caller opens the store read-only (loadConfigToState()), and a
// read-only handle drops every write. The marker lands only when every slot
// write did, so a carry cut short runs again next boot rather than leaving half
// the labels swapped. Out of line, by pointer, so configLoad()'s frame on
// loopTask's measured chain carries none of it.
//
// The labels are carried in RAM first, whatever the store does: this boot runs
// on the carried labels even when nothing can be written, and the next boot
// carries them again from the store, untouched. The one window left open is a
// power cut between the first slot write and the marker (#483): NVS commits
// each key on its own, so a store cut there holds some slots carried and no
// marker, and the next boot swaps those back.
__attribute__((noinline)) void persistSingleSbusLabelCarry(SystemConfig* sys) {
    const size_t carried = rcCarrySingleSbusCh2TriggerLabels(sys);
    Preferences rw;
    if (!rw.begin(NVS_NAMESPACE, false)) {
        PA_LOG_WARN("config", "single SBUS label carry not saved: namespace did not open");
        return;
    }
    // NVS has no transaction across keys: a write that fails part way takes
    // back the slots already written, so the store holds either every label
    // carried and the marker, or the labels as they were and no marker.
    bool written = true;
    size_t landed = 0;
    for (; landed < RC_TRIGGER_SLOT_COUNT && written && carried > 0; ++landed) {
        const RcTriggerPlace& place = RC_MAP_TRIGGER_PLACES[landed];
        const RcTriggerBinding& slot = sys->*place.place;
        if (slot.source != RC_BINDING_SBUS1 && slot.source != RC_BINDING_SBUS2) {
            continue;
        }
        char encoded[64] = {};
        written = formatRcTriggerBinding(encoded, sizeof(encoded), slot) &&
                  rw.putString(place.key, encoded) > 0;
    }
    if (written) {
        written = rw.putBool(CONFIG_RC_SINGLE_LABELS_KEY, true) > 0;
    }
    bool restored = true;
    if (!written && carried > 0) {
        for (size_t i = 0; i < landed; ++i) {
            const RcTriggerPlace& place = RC_MAP_TRIGGER_PLACES[i];
            RcTriggerBinding before = sys->*place.place;
            if (before.source != RC_BINDING_SBUS1 && before.source != RC_BINDING_SBUS2) {
                continue;
            }
            before.source = before.source == RC_BINDING_SBUS1 ? RC_BINDING_SBUS2 : RC_BINDING_SBUS1;
            char encoded[64] = {};
            restored = formatRcTriggerBinding(encoded, sizeof(encoded), before) &&
                       rw.putString(place.key, encoded) > 0 && restored;
        }
    }
    rw.end();
    if (carried > 0) {
        if (written) {
            PA_LOG_INFO("config", "single SBUS on CH2 is SBUS1 now: %u RC trigger labels carried across",
                        (unsigned)carried);
        } else {
            if (restored) {
                PA_LOG_WARN("config", "single SBUS label carry not saved; it runs again next boot");
            } else {
                PA_LOG_WARN("config", "single SBUS label carry cut short and not taken back: "
                                      "check the RC triggers on the RC page");
            }
        }
    }
}

}  // namespace

// Helper: Populate ConfigSnapshot with defaults. Every Setting's default is its
// declaration's (include/config_settings.h); what is set by hand here is the
// rest of the Configuration - the sound bindings, the RC Map, Device WiFi
// Settings, the droid's identity.
void configSnapshotDefaults(ConfigSnapshot* snap) {
    configSettingsDefaults(snap);
    snprintf(snap->system.droid_name, sizeof(snap->system.droid_name), "%s", DROID_NAME_DEFAULT);
    snap->system.mdns_use_name = false;
    snap->drive.speedPresetActive = SpeedPresetId::Normal;

    // No servo endpoints or component types here: a defaulted Servo Output row
    // carries both, and servoOutputTableDefaults() is where they are stated
    // (#345, ADR 0041).

    // Device WiFi Settings default to an Unprovisioned Controller (ADR 0015):
    // no saved posture yet, AP identity pre-filled with the documented,
    // operator-changeable Default AP Credential.
    snap->wifi.provisioned = false;
    snap->wifi.mode = WifiMode::CLIENT;
    snap->wifi.sta_ssid[0] = '\0';
    snap->wifi.sta_password[0] = '\0';
    snprintf(snap->wifi.ap_ssid, sizeof(snap->wifi.ap_ssid), "%s", WIFI_AP_SSID);
    snprintf(snap->wifi.ap_password, sizeof(snap->wifi.ap_password), "%s", WIFI_DEFAULT_AP_PASSWORD);


    // The RC Map's places take their defaults from the place table
    // (include/rc_map_store.h); the legacy arm and sound bindings below are
    // not RC Map places.
    for (const RcAxisPlace& place : RC_MAP_AXIS_PLACES) {
        snap->system.*place.place = rcAxisPlaceDefault(place);
    }
    for (const RcTriggerPlace& place : RC_MAP_TRIGGER_PLACES) {
        snap->system.*place.place = rcTriggerPlaceDefault(place);
    }

    snap->system.rc_pwm_arm1 = defaultPwmBinding(4);
    snap->system.rc_pwm_arm2 = defaultPwmBinding(5);
    snap->system.rc_pwm_audio = defaultPwmBinding(6);
    snap->system.rc_sbus_arm1 = defaultSbusBinding(RC_BINDING_SBUS2, 2);
    snap->system.rc_sbus_arm2 = defaultSbusBinding(RC_BINDING_SBUS2, 3);
    snap->system.rc_sbus_audio = disabledRcBinding();
}

// =============================================================================
// Public API Implementation
// =============================================================================

WifiConfigView wifiConfigToView(const WifiConfig& cfg) {
    WifiConfigView view = {};
    view.provisioned = cfg.provisioned;
    view.mode = cfg.mode;
    snprintf(view.sta_ssid, sizeof(view.sta_ssid), "%s", cfg.sta_ssid);
    view.sta_password_set = cfg.sta_password[0] != '\0';
    snprintf(view.ap_ssid, sizeof(view.ap_ssid), "%s", cfg.ap_ssid);
    view.ap_password_set = cfg.ap_password[0] != '\0';
    return view;
}

bool wifiConfigsDiffer(const WifiConfig& a, const WifiConfig& b) {
    return a.provisioned != b.provisioned || a.mode != b.mode ||
           strcmp(a.sta_ssid, b.sta_ssid) != 0 || strcmp(a.sta_password, b.sta_password) != 0 ||
           strcmp(a.ap_ssid, b.ap_ssid) != 0 || strcmp(a.ap_password, b.ap_password) != 0;
}

ConfigSnapshot configCache = {};
WifiConfig activeWifiConfig = {};
RcInputActiveConfig activeRcInputConfig = {};
bool activeWifiRecovery = false;
WifiBootPosture activeWifiBootPosture = WifiBootPosture::PROVISIONING;
bool activeDomeEnabled = false;
bool activeAudioEnabled = false;
// Packed bitmask, 2 B: bit i is kComponentToggleFields[i]'s value as booted.
// See include/config_cache.h and include/console_config_fields.h.
uint16_t activeComponentToggleMask = 0;
// The Sound Component Member as booted. 0 is no row's `value`, so "setup() has
// not run yet" is distinguishable from any real member.
uint8_t activeSoundMember = 0;
// The body servo controller as booted (#444), on the same terms.
uint8_t activeBodyServoMember = 0;
portMUX_TYPE configCacheMux = portMUX_INITIALIZER_UNLOCKED;

// One change stamp per RC Map trigger place, in the place table's order
// (include/rc_map_store.h), guarded by configCacheMux like the cache itself.
// Moved by rcMapStoreStampChanges() wherever a whole snapshot is written into
// the cache - configCacheApplyKeepingLive(), the one write of configCache.system's
// trigger places, which configCacheApply() and configCacheReplace() go through
// too - so a save, a restore, a factory reset and the boot load all move it.
// RAM only, never stored, and kept beside the cache rather than in
// ConfigSnapshot so no snapshot copy on a task's stack carries it (#490).
static uint16_t s_rcTriggerStamps[RC_TRIGGER_SLOT_COUNT] = {};

// The addressed Servo Output rows, live (ADR 0041).
//
// Zero-initialised like configCache above, and filled by configLoadServoOutputs()
// from main's boot path before any task starts -- the same boot-order contract
// configCacheReplace() already relies on. A reader that runs before that sees a
// count of zero, which is the truthful answer at that point rather than a
// guessed row.
static ServoOutputTable servoOutputCache = {};

// Which of `main`'s servo pairs the band narrowed on the way onto a row, and
// what they were (#417, ServoLegacyNarrowing). Filled beside the rows by
// configLoadServoOutputs(); a set's bit is cleared by the first edit that
// reaches its row, and configSaveServoOutputs() keeps the keys of every set
// whose bit is still set. Guarded by configCacheMux like the rows.
static ServoLegacyNarrowing servoLegacyNarrowingCache = {};

void configCacheRead(ConfigSnapshot* out) {
    if (out == nullptr) {
        return;
    }
    taskENTER_CRITICAL(&configCacheMux);
    *out = configCache;
    taskEXIT_CRITICAL(&configCacheMux);
}

void configCacheReadDome(DomeConfig* out) {
    if (out == nullptr) {
        return;
    }
    taskENTER_CRITICAL(&configCacheMux);
    *out = configCache.dome;
    taskEXIT_CRITICAL(&configCacheMux);
}

bool configCacheDomeEnabled() {
    bool enabled;
    taskENTER_CRITICAL(&configCacheMux);
    enabled = configCache.system.enable_dome_esc;
    taskEXIT_CRITICAL(&configCacheMux);
    return enabled;
}

bool configCacheDriveEnabled() {
    bool enabled;
    taskENTER_CRITICAL(&configCacheMux);
    enabled = configCache.system.enable_drive;
    taskEXIT_CRITICAL(&configCacheMux);
    return enabled;
}

uint8_t configCacheServoOutputCount() {
    uint8_t count;
    taskENTER_CRITICAL(&configCacheMux);
    count = servoOutputCache.count;
    taskEXIT_CRITICAL(&configCacheMux);
    return count;
}

// One row at a time, deliberately: the whole table is far larger than anything
// this cache hands out by value, and a task that wants one output should not
// pay for twenty-four.
bool configCacheReadServoOutput(uint8_t index, ServoOutputRow* out) {
    if (out == nullptr || index >= SERVO_OUTPUT_ROW_MAX) {
        return false;
    }
    bool live;
    taskENTER_CRITICAL(&configCacheMux);
    live = index < servoOutputCache.count;
    if (live) {
        *out = servoOutputCache.rows[index];
    }
    taskEXIT_CRITICAL(&configCacheMux);
    return live;
}

// The runtime write onto a row's endpoints and component (ADR 0041). A Part's
// place on the rows is moved by configCacheMoveServoOutputPart() below.
//
// The Apply Core that validates a builder's numbers is pure -- it cannot reach
// this table (ADR 0011) -- so it records what the request asked for as a list
// of addressed edits and the Commit Step hands them here. Without this a
// builder would calibrate an arm, get the old value back on the next read, and
// watch the droid drive to it.
//
// Only from the Commit Step. Nothing on the boot path may call it:
// configLoadServoOutputs() has already read the stored rows there, and pushing
// an edit over the top would undo exactly that.
//
// An edit naming an Output Address no live row has is a no-op rather than a
// repair, which is what an expander's unfitted channel should be: nothing to
// change, and nothing to report.
//
// Returns what the component band moved, in the same report the loader fills,
// so a value changing under a builder is said in one voice wherever it happens.
ServoOutputRepairReport configCacheApplyServoOutputEdits(const ServoOutputEdit* edits,
                                                         size_t count) {
    configWriteWindowExpectHeld("configCacheApplyServoOutputEdits");
    ServoOutputRepairReport report = {};
    if (edits == nullptr) {
        return report;
    }
    // The whole pass is inside one critical section: it is bounded by the edit
    // count, does no allocation and no I/O, and a half-applied table is a table
    // a reader could catch mid-edit.
    taskENTER_CRITICAL(&configCacheMux);
    // A Part a stated list names comes off the row it is on now first, so no
    // reader - and no edit below - ever sees it on two Outputs (ADR 0050).
    (void)servoOutputTableReleaseStatedParts(&servoOutputCache, edits, count);
    for (size_t i = 0; i < count; ++i) {
        const uint8_t index =
            servoOutputTableFindByAddress(servoOutputCache, edits[i].driver, edits[i].channel);
        if (index >= SERVO_OUTPUT_ROW_MAX) {
            continue;
        }
        const uint16_t repaired = servoOutputApplyEdit(&servoOutputCache.rows[index], edits[i]);
        // A save of this Output, which is what ends a narrowing: the builder
        // has now said what they want here, so `main`'s pair is no longer the
        // only record of their numbers and the next save may remove it.
        if (edits[i].driver == SERVO_DRIVER_LEDC) {
            const size_t set = servoLegacyFieldSetForChannel(edits[i].channel);
            if (set < SERVO_LEGACY_FIELD_SET_COUNT) {
                servoLegacyNarrowingCache.sets &= (uint8_t)~(1u << set);
            }
        }
        if (repaired == 0) {
            continue;
        }
        if ((repaired & SERVO_FIELD_OPEN) != 0) {
            report.openMovedRows |= (uint32_t)1u << index;
        }
        if ((repaired & SERVO_FIELD_CLOSE) != 0) {
            report.closeMovedRows |= (uint32_t)1u << index;
        }
        if ((repaired & SERVO_FIELD_CENTRE) != 0 && edits[i].kind == SERVO_EDIT_TYPED) {
            report.centreMovedRows |= (uint32_t)1u << index;
        }
        if (report.rowsRepaired == 0) {
            report.firstRow = index;
            report.firstRowMask = repaired;
        }
        report.rowsRepaired++;
        for (uint8_t bit = 0; bit < SERVO_OUTPUT_FIELD_COUNT; ++bit) {
            if ((repaired & (uint16_t)(1u << bit)) != 0) {
                report.fieldsRepaired++;
            }
        }
    }
    taskEXIT_CRITICAL(&configCacheMux);
    return report;
}

bool configCacheReadServoOutputNarrowedFrom(ServoOutputDriver driver, uint8_t channel,
                                            uint16_t* openUs, uint16_t* closeUs) {
    if (openUs == nullptr || closeUs == nullptr || driver != SERVO_DRIVER_LEDC) {
        return false;
    }
    const size_t set = servoLegacyFieldSetForChannel(channel);
    if (set >= SERVO_LEGACY_FIELD_SET_COUNT) {
        return false;
    }
    bool narrowed;
    taskENTER_CRITICAL(&configCacheMux);
    narrowed = (servoLegacyNarrowingCache.sets & (1u << set)) != 0;
    if (narrowed) {
        *openUs = servoLegacyNarrowingCache.openUs[set];
        *closeUs = servoLegacyNarrowingCache.closeUs[set];
    }
    taskEXIT_CRITICAL(&configCacheMux);
    return narrowed;
}

// The runtime write onto a Part's place (ADR 0050, #347).
//
// One critical section for the whole move: taking the Part off one row and
// putting it on another are two list writes, and a reader that ran between them
// would see a Part no Output drives -- which the sequence engine answers as
// part-not-assigned, on a Part that was wired the whole time. Bounded by the
// table size and the slot count, with no allocation and no I/O, the same
// argument configCacheApplyServoOutputEdits() makes for its own pass.
ServoPartMoveOutcome configCacheMoveServoOutputPart(const ServoOutputPartMove& move) {
    configWriteWindowExpectHeld("configCacheMoveServoOutputPart");
    taskENTER_CRITICAL(&configCacheMux);
    const ServoPartMoveOutcome outcome = servoOutputTableMovePart(&servoOutputCache, move);
    taskEXIT_CRITICAL(&configCacheMux);
    return outcome;
}

void configCacheTicksFollowParts(SystemConfig* system) {
    for (const BoardOutput& output : BOARD_OUTPUTS) {
        boardOutputTickFollowsParts(
            system, &output, configCacheServoOutputPartCountAt(SERVO_DRIVER_LEDC, output.channel));
    }
}

uint8_t configCacheAddServoOutputRows(ServoOutputDriver driver, uint8_t channelCount,
                                      uint8_t* missing) {
    taskENTER_CRITICAL(&configCacheMux);
    const uint8_t added =
        servoOutputTableAddDriverRows(&servoOutputCache, driver, channelCount, missing);
    taskEXIT_CRITICAL(&configCacheMux);
    return added;
}

uint8_t configCacheServoOutputPartCountAt(ServoOutputDriver driver, uint8_t channel) {
    uint8_t count = 0;
    taskENTER_CRITICAL(&configCacheMux);
    const uint8_t index = servoOutputTableFindByAddress(servoOutputCache, driver, channel);
    if (index < SERVO_OUTPUT_ROW_MAX) {
        count = servoOutputPartCount(servoOutputCache.rows[index]);
    }
    taskEXIT_CRITICAL(&configCacheMux);
    return count;
}

// -----------------------------------------------------------------------------
// The three questions the servo drive path asks of a row  --  answered as
// values, never as a row.
//
// All live here rather than as one find-me-the-row accessor because their
// caller is ServoTask, whose worst-case static chain is a measured constant
// (SERVO_TASK_MEASURED_CHAIN_BYTES, include/config.h) that ADR 0040's checker
// re-derives from the linked image on every slice. A ServoOutputRow is 72 B on
// both chips (it holds nothing wider than a uint16_t, so it is 2-byte aligned
// on the classic ESP32 and the P4 alike), so handing one out puts 72 B on a
// Core 1 real-time frame to answer a question whose answer is two numbers or
// one. A caller that only wants an endpoint pair should not pay for a Part
// list, a Motion Profile and a boot behaviour it will not read.
//
// None of them copies a row inside this file either: the clamp takes its row by
// reference and the pair and the Motion Profile are read field by field, all
// straight out of the live table under the lock.
// -----------------------------------------------------------------------------

// The pulse width this output will actually be driven to, bounded by what the
// component fitted to it takes (ADR 0041). *component comes back so a caller
// that wants to say what moved the number can name the part without holding the
// row it came from.
//
// With no live row addressed there, the request is returned unchanged and
// *component is SERVO_COMP_NONE: an output the table does not describe has no
// band to be held to, and clamping it into the cautious one would be inventing
// a component nobody fitted. The two cases stay apart at the caller because a
// returned value equal to the request is, by construction, nothing to report.
uint16_t configCacheClampServoOutputPulse(ServoOutputDriver driver, uint8_t channel,
                                          uint16_t requestedUs, ServoComponentType* component) {
    uint16_t clamped = requestedUs;
    taskENTER_CRITICAL(&configCacheMux);
    const uint8_t index = servoOutputTableFindByAddress(servoOutputCache, driver, channel);
    if (index < SERVO_OUTPUT_ROW_MAX) {
        clamped = servoOutputClampPulse(servoOutputCache.rows[index], requestedUs);
        if (component != nullptr) {
            *component = servoOutputCache.rows[index].component;
        }
    } else if (component != nullptr) {
        *component = SERVO_COMP_NONE;
    }
    taskEXIT_CRITICAL(&configCacheMux);
    return clamped;
}

// The Endpoint Pair of the output addressed there, directional: `open` is
// whichever number the builder recorded as open, larger or smaller than close.
// False when no live row is addressed there, and the out-params are untouched
// so a caller's own fallback stands.
bool configCacheReadServoOutputEndpoints(ServoOutputDriver driver, uint8_t channel,
                                         uint16_t* openUs, uint16_t* closeUs) {
    if (openUs == nullptr || closeUs == nullptr) {
        return false;
    }
    bool found;
    taskENTER_CRITICAL(&configCacheMux);
    const uint8_t index = servoOutputTableFindByAddress(servoOutputCache, driver, channel);
    found = index < SERVO_OUTPUT_ROW_MAX;
    if (found) {
        *openUs = servoOutputCache.rows[index].open_us;
        *closeUs = servoOutputCache.rows[index].close_us;
    }
    taskEXIT_CRITICAL(&configCacheMux);
    return found;
}

// The Output that drives a Part and its Endpoint Pair, for a puppet string
// (#442). The rows are walked in place under the lock, so the caller's frame
// carries four values rather than a row; a Part is driven by at most one Output
// (servoOutputTableEnforcePartOwnership()), so the first row that claims it is
// the only one. False, with the out-params untouched, when none does.
bool configCacheReadPartOutputEnds(const char* part, ServoOutputAddress* output,
                                   uint16_t* openUs, uint16_t* closeUs) {
    if (part == nullptr || output == nullptr || openUs == nullptr || closeUs == nullptr) {
        return false;
    }
    bool found = false;
    taskENTER_CRITICAL(&configCacheMux);
    for (uint8_t i = 0; i < servoOutputCache.count && i < SERVO_OUTPUT_ROW_MAX; ++i) {
        const ServoOutputRow& row = servoOutputCache.rows[i];
        if (servoOutputDrivesPart(row, part)) {
            *output = {row.driver, row.channel};
            *openUs = row.open_us;
            *closeUs = row.close_us;
            found = true;
            break;
        }
    }
    taskEXIT_CRITICAL(&configCacheMux);
    return found;
}

// The centre recorded for the Output addressed there: where a Find by Moving
// run puts a free Output before it nudges it (#411). One number, for the same
// reason as the pair above. False, with *centreUs untouched, when no live row
// is addressed there.
bool configCacheReadServoOutputCentre(ServoOutputDriver driver, uint8_t channel,
                                      uint16_t* centreUs) {
    if (centreUs == nullptr) {
        return false;
    }
    bool found;
    taskENTER_CRITICAL(&configCacheMux);
    const uint8_t index = servoOutputTableFindByAddress(servoOutputCache, driver, channel);
    found = index < SERVO_OUTPUT_ROW_MAX;
    if (found) {
        *centreUs = servoOutputCache.rows[index].centre_us;
    }
    taskEXIT_CRITICAL(&configCacheMux);
    return found;
}

// The Motion Profile a move is planned from, read straight out of the live
// table under the lock like the pair above, by reference rather than as a row
// copy. servoMotionProfileOf() orders the ends through servoOutputLowUs() /
// servoOutputHighUs() and takes the ease through servoOutputEffectiveEasing(),
// so ServoTask neither sorts a directional pair nor sees an overshoot on an
// Output nobody has measured.
bool configCacheReadServoOutputMotionProfile(ServoOutputDriver driver, uint8_t channel,
                                             ServoMotionProfile* profile) {
    if (profile == nullptr) {
        return false;
    }
    bool found;
    taskENTER_CRITICAL(&configCacheMux);
    const uint8_t index = servoOutputTableFindByAddress(servoOutputCache, driver, channel);
    found = index < SERVO_OUTPUT_ROW_MAX;
    if (found) {
        *profile = servoMotionProfileOf(servoOutputCache.rows[index]);
    }
    taskEXIT_CRITICAL(&configCacheMux);
    return found;
}

ServoComponentType configCacheReadServoOutputComponent(ServoOutputDriver driver, uint8_t channel) {
    ServoComponentType component = SERVO_COMP_NONE;
    taskENTER_CRITICAL(&configCacheMux);
    const uint8_t index = servoOutputTableFindByAddress(servoOutputCache, driver, channel);
    if (index < SERVO_OUTPUT_ROW_MAX) {
        component = servoOutputCache.rows[index].component;
    }
    taskEXIT_CRITICAL(&configCacheMux);
    return component;
}

uint16_t configCacheReadServoOutputReleaseMs(ServoOutputDriver driver, uint8_t channel) {
    uint16_t releaseMs = SERVO_RELEASE_MS_NEVER;
    taskENTER_CRITICAL(&configCacheMux);
    const uint8_t index = servoOutputTableFindByAddress(servoOutputCache, driver, channel);
    if (index < SERVO_OUTPUT_ROW_MAX) {
        releaseMs = outputWireReleaseAfterMs(servoOutputCache.rows[index]);
    }
    taskEXIT_CRITICAL(&configCacheMux);
    return releaseMs;
}

uint8_t configCacheReadServoOutputLedCount(ServoOutputDriver driver, uint8_t channel) {
    uint8_t ledCount = SERVO_LIGHT_LEDS_DEFAULT;
    taskENTER_CRITICAL(&configCacheMux);
    const uint8_t index = servoOutputTableFindByAddress(servoOutputCache, driver, channel);
    if (index < SERVO_OUTPUT_ROW_MAX) {
        ledCount = servoOutputCache.rows[index].led_count;
    }
    taskEXIT_CRITICAL(&configCacheMux);
    return ledCount;
}

bool configCacheOutputIsWired(size_t boardOutputIndex) {
    bool wired;
    taskENTER_CRITICAL(&configCacheMux);
    wired = boardOutputIsWired(configCache.system, boardOutputIndex);
    taskEXIT_CRITICAL(&configCacheMux);
    return wired;
}

void configCacheReadRcActionContext(RcAudioCategorySnapshot* categories,
                                    SpeedPresetId* speedPresetActive) {
    taskENTER_CRITICAL(&configCacheMux);
    if (categories != nullptr) {
        const AudioConfig& audio = configCache.audio;
        categories->gen_lo = audio.snd_cat_gen_lo;
        categories->gen_hi = audio.snd_cat_gen_hi;
        categories->chat_lo = audio.snd_cat_chat_lo;
        categories->chat_hi = audio.snd_cat_chat_hi;
        categories->hap_lo = audio.snd_cat_hap_lo;
        categories->hap_hi = audio.snd_cat_hap_hi;
        categories->proc_lo = audio.snd_cat_proc_lo;
        categories->proc_hi = audio.snd_cat_proc_hi;
        categories->sad_lo = audio.snd_cat_sad_lo;
        categories->sad_hi = audio.snd_cat_sad_hi;
        categories->sent_lo = audio.snd_cat_sent_lo;
        categories->sent_hi = audio.snd_cat_sent_hi;
        categories->hum_lo = audio.snd_cat_hum_lo;
        categories->hum_hi = audio.snd_cat_hum_hi;
        categories->scrm_lo = audio.snd_cat_scrm_lo;
        categories->scrm_hi = audio.snd_cat_scrm_hi;
        categories->ooh_lo = audio.snd_cat_ooh_lo;
        categories->ooh_hi = audio.snd_cat_ooh_hi;
        categories->alrm_lo = audio.snd_cat_alrm_lo;
        categories->alrm_hi = audio.snd_cat_alrm_hi;
        categories->snarky_lo = audio.snd_cat_snarky_lo;
        categories->snarky_hi = audio.snd_cat_snarky_hi;
        categories->whis_lo = audio.snd_cat_whis_lo;
        categories->whis_hi = audio.snd_cat_whis_hi;
    }
    if (speedPresetActive != nullptr) {
        *speedPresetActive = configCache.drive.speedPresetActive;
    }
    taskEXIT_CRITICAL(&configCacheMux);
}

size_t configCacheReadRcTriggerSlots(RcTriggerBinding* out, uint16_t* stamps, size_t cap) {
    if (out == nullptr) {
        return 0;
    }
    taskENTER_CRITICAL(&configCacheMux);
    const size_t count = rcTriggerSlotsCopy(configCache.system, out, cap);
    if (stamps != nullptr) {
        for (size_t i = 0; i < count; ++i) {
            stamps[i] = s_rcTriggerStamps[i];
        }
    }
    taskEXIT_CRITICAL(&configCacheMux);
    return count;
}

void configCacheReadRcAxes(uint8_t mode, RcBindingConfig* driveSpeed, RcBindingConfig* driveSteer,
                           RcBindingConfig* domeSpeed) {
    if (driveSpeed == nullptr || driveSteer == nullptr || domeSpeed == nullptr) {
        return;
    }
    taskENTER_CRITICAL(&configCacheMux);
    rcMapReadAxes(configCache.system, static_cast<RcInputMode>(mode), driveSpeed, driveSteer, domeSpeed);
    taskEXIT_CRITICAL(&configCacheMux);
}

uint32_t configCacheSbusTimeoutMs() {
    taskENTER_CRITICAL(&configCacheMux);
    const uint32_t timeoutMs = configCache.drive.sbusTimeoutMs;
    taskEXIT_CRITICAL(&configCacheMux);
    return timeoutMs;
}

#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC || PA_CAP_DRIVE_BACKEND_SABERTOOTH
void configCacheReadFootMix(FootMixSettings* settings, int16_t* speedLimitMax) {
    taskENTER_CRITICAL(&configCacheMux);
    settings->reverseLeft = configCache.drive.footReverseLeft;
    settings->reverseRight = configCache.drive.footReverseRight;
    settings->swap = configCache.drive.footSwap;
    *speedLimitMax = configCache.drive.speedLimitMax;
    taskEXIT_CRITICAL(&configCacheMux);
}
#endif

#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
uint8_t configCacheVescEsc2CanId() {
    taskENTER_CRITICAL(&configCacheMux);
    const uint8_t canId = configCache.system.vesc_esc2_can_id;
    taskEXIT_CRITICAL(&configCacheMux);
    return canId;
}

uint8_t configCacheVescPolePairs() {
    taskENTER_CRITICAL(&configCacheMux);
    const uint8_t polePairs = configCache.system.vesc_pole_pairs;
    taskEXIT_CRITICAL(&configCacheMux);
    return polePairs;
}

uint8_t configCacheVescMaxDutyPct() {
    taskENTER_CRITICAL(&configCacheMux);
    const uint8_t maxDutyPct = configCache.system.vesc_max_duty_pct;
    taskEXIT_CRITICAL(&configCacheMux);
    return maxDutyPct;
}
#endif

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
uint32_t configCacheSabertoothBaud() {
    taskENTER_CRITICAL(&configCacheMux);
    const uint8_t stored = configCache.system.sabertooth_baud;
    taskEXIT_CRITICAL(&configCacheMux);
    return sabertoothBaudRate(stored);
}
#endif

uint32_t configCacheCadenceFloorMs() {
    taskENTER_CRITICAL(&configCacheMux);
    const uint32_t storedMs = configCache.system.cadence_floor_ms;
    taskEXIT_CRITICAL(&configCacheMux);
    return sequenceCadenceFloorInUse(storedMs);
}

void configCacheReadWifi(WifiConfig* out) {
    if (out == nullptr) {
        return;
    }
    taskENTER_CRITICAL(&configCacheMux);
    *out = configCache.wifi;
    taskEXIT_CRITICAL(&configCacheMux);
}

void configCacheSetActiveWifi(const WifiConfig& cfg) {
    taskENTER_CRITICAL(&configCacheMux);
    activeWifiConfig = cfg;
    taskEXIT_CRITICAL(&configCacheMux);
}

void configCacheReadActiveWifi(WifiConfig* out) {
    if (out == nullptr) {
        return;
    }
    taskENTER_CRITICAL(&configCacheMux);
    *out = activeWifiConfig;
    taskEXIT_CRITICAL(&configCacheMux);
}

// See declaration comment in config_cache.h.
bool configCacheReadActiveWifiProvisioned() {
    taskENTER_CRITICAL(&configCacheMux);
    const bool provisioned = activeWifiConfig.provisioned;
    taskEXIT_CRITICAL(&configCacheMux);
    return provisioned;
}

// See declaration comment in config_store.h.
void configCacheSetActiveWifiRecovery(bool recovering) {
    taskENTER_CRITICAL(&configCacheMux);
    activeWifiRecovery = recovering;
    taskEXIT_CRITICAL(&configCacheMux);
}

// See declaration comment in config_store.h.
bool configCacheReadActiveWifiRecovery() {
    bool result;
    taskENTER_CRITICAL(&configCacheMux);
    result = activeWifiRecovery;
    taskEXIT_CRITICAL(&configCacheMux);
    return result;
}

// See declaration comment in config_cache.h.
void configCacheSetActiveWifiBootPosture(WifiBootPosture posture) {
    taskENTER_CRITICAL(&configCacheMux);
    activeWifiBootPosture = posture;
    taskEXIT_CRITICAL(&configCacheMux);
}

// See declaration comment in config_cache.h.
WifiBootPosture configCacheReadActiveWifiBootPosture() {
    WifiBootPosture result;
    taskENTER_CRITICAL(&configCacheMux);
    result = activeWifiBootPosture;
    taskEXIT_CRITICAL(&configCacheMux);
    return result;
}

// See declaration comment in config_cache.h.
void configCacheSetActiveDomeEnabled(bool enabled) {
    taskENTER_CRITICAL(&configCacheMux);
    activeDomeEnabled = enabled;
    taskEXIT_CRITICAL(&configCacheMux);
}

// See declaration comment in config_cache.h.
bool configCacheReadActiveDomeEnabled() {
    bool result;
    taskENTER_CRITICAL(&configCacheMux);
    result = activeDomeEnabled;
    taskEXIT_CRITICAL(&configCacheMux);
    return result;
}

// See declaration comment in config_cache.h.
void configCacheSetActiveAudioEnabled(bool enabled) {
    taskENTER_CRITICAL(&configCacheMux);
    activeAudioEnabled = enabled;
    taskEXIT_CRITICAL(&configCacheMux);
}

// See declaration comment in config_cache.h.
bool configCacheReadActiveAudioEnabled() {
    bool result;
    taskENTER_CRITICAL(&configCacheMux);
    result = activeAudioEnabled;
    taskEXIT_CRITICAL(&configCacheMux);
    return result;
}

// See declaration comment in config_cache.h.
void configCacheSetActiveComponentToggles(const SystemConfig& system) {
    uint16_t mask = 0;
    for (size_t i = 0; i < kComponentToggleFieldCount; ++i) {
        if (system.*(kComponentToggleFields[i].field)) {
            mask |= (uint16_t)(1u << i);
        }
    }
    taskENTER_CRITICAL(&configCacheMux);
    activeComponentToggleMask = mask;
    taskEXIT_CRITICAL(&configCacheMux);
}

// See declaration comment in config_cache.h.
bool configCacheReadActiveComponentToggle(size_t bitIndex) {
    bool result;
    taskENTER_CRITICAL(&configCacheMux);
    result = (activeComponentToggleMask & (uint16_t)(1u << bitIndex)) != 0;
    taskEXIT_CRITICAL(&configCacheMux);
    return result;
}

// See declaration comment in config_cache.h.
void configCacheSetActiveSoundMember(uint8_t memberValue) {
    taskENTER_CRITICAL(&configCacheMux);
    activeSoundMember = memberValue;
    taskEXIT_CRITICAL(&configCacheMux);
}

// See declaration comment in config_cache.h.
uint8_t configCacheReadActiveSoundMember() {
    uint8_t result;
    taskENTER_CRITICAL(&configCacheMux);
    result = activeSoundMember;
    taskEXIT_CRITICAL(&configCacheMux);
    return result;
}

// See declaration comment in config_cache.h.
uint8_t configCacheReadSoundMember() {
    uint8_t result;
    taskENTER_CRITICAL(&configCacheMux);
    result = configCache.system.sound_member;
    taskEXIT_CRITICAL(&configCacheMux);
    return result;
}

// See declaration comment in config_cache.h.
void configCacheSetActiveBodyServoMember(uint8_t memberValue) {
    taskENTER_CRITICAL(&configCacheMux);
    activeBodyServoMember = memberValue;
    taskEXIT_CRITICAL(&configCacheMux);
}

// See declaration comment in config_cache.h.
uint8_t configCacheReadActiveBodyServoMember() {
    uint8_t result;
    taskENTER_CRITICAL(&configCacheMux);
    result = activeBodyServoMember;
    taskEXIT_CRITICAL(&configCacheMux);
    return result;
}

// See declaration comment in config_cache.h.
uint8_t configCacheReadRcMember() {
    uint8_t result;
    taskENTER_CRITICAL(&configCacheMux);
    result = configCache.system.rc_member;
    taskEXIT_CRITICAL(&configCacheMux);
    return result;
}

// Live log level, published on every cache apply. Read lock-free by the log
// macros: a single aligned byte is atomic on this core, and the log path runs
// on Core 1 real-time loops where a critical section per suppressed log call
// is not acceptable.
static volatile uint8_t s_liveLogLevel = 0;

static void markRcConfigDirty() {
    taskENTER_CRITICAL(&robotStateMux);
    robotState.rcConfigDirty = true;
    taskEXIT_CRITICAL(&robotStateMux);
}

// See declaration comment in config_cache.h.
void configCacheApply(const ConfigSnapshot& snap) {
    configCacheApplyKeepingLive(snap, false, false);
}

// See declaration comment in config_cache.h.
void configCacheReplace(const ConfigSnapshot& snap) {
    configCacheApplyKeepingLive(snap, true, true);
}

// See declaration comment in config_cache.h.
void configCacheApplyKeepingLive(const ConfigSnapshot& snap, bool speedLimitStated,
                                 bool stationaryStated) {
    configWriteWindowExpectHeld("configCacheApplyKeepingLive");
    taskENTER_CRITICAL(&configCacheMux);
    const int16_t liveLimit = configCache.drive.speedLimitMax;
    const SpeedPresetId livePreset = configCache.drive.speedPresetActive;
    const bool liveStationary = configCache.system.stationary;
    rcMapStoreStampChanges(configCache.system, snap.system, s_rcTriggerStamps);
    configCache = snap;
    if (!speedLimitStated) {
        configCache.drive.speedLimitMax = liveLimit;
        configCache.drive.speedPresetActive = livePreset;
    }
    if (!stationaryStated) {
        configCache.system.stationary = liveStationary;
    }
    taskEXIT_CRITICAL(&configCacheMux);
    s_liveLogLevel = snap.system.logLevel;

    markRcConfigDirty();
}

// See declaration comment in config_cache.h. The three preset values are
// held to the drive cap here as well as on load and at the config door: this
// is the value DriveTask is about to drive at, and the clamp costs nothing.
int16_t configCacheSelectSpeedPreset(SpeedPresetId preset) {
    taskENTER_CRITICAL(&configCacheMux);
    DriveConfig& drive = configCache.drive;
    const int16_t limit = speedPresetValueForId(
        preset, constrain(drive.speedPresetSlow, (int16_t)0, (int16_t)SPEED_LIMIT_MAX),
        constrain(drive.speedPresetNormal, (int16_t)0, (int16_t)SPEED_LIMIT_MAX),
        constrain(drive.speedPresetTurbo, (int16_t)0, (int16_t)SPEED_LIMIT_MAX));
    drive.speedLimitMax = limit;
    drive.speedPresetActive = preset;
    taskEXIT_CRITICAL(&configCacheMux);

    markRcConfigDirty();
    return limit;
}

void configCacheSetSpeedLimit(int16_t speedLimitMax, SpeedPresetId preset) {
    taskENTER_CRITICAL(&configCacheMux);
    configCache.drive.speedLimitMax = speedLimitMax;
    configCache.drive.speedPresetActive = preset;
    taskEXIT_CRITICAL(&configCacheMux);

    markRcConfigDirty();
}

// See declaration comment in config_cache.h. Deliberately NOT a call to
// configCacheApply(): the point of this setter is to touch one field and to
// leave the RC mapping dirty flag alone.
void configCacheSetStationary(bool stationary) {
    taskENTER_CRITICAL(&configCacheMux);
    configCache.system.stationary = stationary;
    taskEXIT_CRITICAL(&configCacheMux);
}

// Project SystemConfig into the RC values that take effect only at boot. main
// calls this after NVS load so later saves remain pending without changing the
// running decoder/mapping/reporting posture (ADR 0027).
RcInputActiveConfig rcInputActiveConfigFromSystem(const SystemConfig& system) {
    RcInputActiveConfig out = {};
    out.mode = system.rc_input_mode;
    out.useCh2 = system.single_sbus_use_ch2;
    out.enableRc[0] = system.enable_rc_ch1;
    out.enableRc[1] = system.enable_rc_ch2;
    out.enableRc[2] = system.enable_rc_ch3;
    out.enableRc[3] = system.enable_rc_ch4;
    out.enableRc[4] = system.enable_rc_ch5;
    out.enableRc[5] = system.enable_rc_ch6;
    out.enableDome = system.enable_dome_esc;
    out.enableArm1 = system.enable_arm1;
    out.enableArm2 = system.enable_arm2;
    out.enableSound = system.enable_audio;
    return out;
}

// Publish the immutable RC boot projection under the cache lock. main calls
// this once before starting RC and web tasks so all consumers share one truth.
void configCacheSetActiveRcInput(const RcInputActiveConfig& cfg) {
    taskENTER_CRITICAL(&configCacheMux);
    activeRcInputConfig = cfg;
    taskEXIT_CRITICAL(&configCacheMux);
}

// Copy the boot-active RC posture safely. RC input and RC-facing diagnostics
// call this instead of treating newly saved staged settings as already active.
void configCacheReadActiveRcInput(RcInputActiveConfig* out) {
    if (out == nullptr) {
        return;
    }
    taskENTER_CRITICAL(&configCacheMux);
    *out = activeRcInputConfig;
    taskEXIT_CRITICAL(&configCacheMux);
}

uint8_t configCurrentLogLevel() {
    uint8_t level = s_liveLogLevel;
    return level == 0 ? PA_LOG_LEVEL : level;
}

void configResolvedMdnsHostname(const SystemConfig& system, char* out, size_t outSize) {
    if (out == nullptr || outSize == 0) {
        return;
    }
    const char* host =
        (system.mdns_use_name && system.droid_name[0] != '\0') ? system.droid_name : WIFI_MDNS_HOST;
    snprintf(out, outSize, "%s", host);
    for (size_t i = 0; out[i] != '\0'; ++i) {
        if (out[i] >= 'A' && out[i] <= 'Z') {
            out[i] = (char)(out[i] - 'A' + 'a');
        }
    }
}

void configCacheResolvedMdnsHostname(char* out, size_t outSize) {
    if (out == nullptr || outSize == 0) {
        return;
    }
    ConfigSnapshot snap = {};
    configCacheRead(&snap);
    configResolvedMdnsHostname(snap.system, out, outSize);
}

// A track, an interval or a category bound, by the key POST /api/audio/tracks
// takes it under: the tracks door's own audio Settings (include/config_settings.h),
// never the volume or a mood mask.
bool configAudioGetTrackByKey(const AudioConfig& config, const char* key, uint16_t* out) {
    const ConfigSetting* setting = audioSettingByName(key, SettingDoor::AudioTracks);
    if (setting == nullptr || out == nullptr) {
        return false;
    }
    uint16_t value = 0;
    memcpy(&value, reinterpret_cast<const uint8_t*>(&config) + setting->offset, sizeof(value));
    *out = value;
    return true;
}

bool configAudioSetTrackByKey(AudioConfig* config, const char* key, uint16_t value) {
    const ConfigSetting* setting = audioSettingByName(key, SettingDoor::AudioTracks);
    if (setting == nullptr || config == nullptr) {
        return false;
    }
    memcpy(reinterpret_cast<uint8_t*>(config) + setting->offset, &value, sizeof(value));
    return true;
}

const char* configAudioCategoryCompanionKey(const char* key) {
    if (key == nullptr) {
        return nullptr;
    }

    constexpr const char* PAIRS[][2] = {
        {"snd_cat_gen_lo", "snd_cat_gen_hi"},
        {"snd_cat_chat_lo", "snd_cat_chat_hi"},
        {"snd_cat_hap_lo", "snd_cat_hap_hi"},
        {"snd_cat_proc_lo", "snd_cat_proc_hi"},
        {"snd_cat_sad_lo", "snd_cat_sad_hi"},
        {"snd_cat_sent_lo", "snd_cat_sent_hi"},
        {"snd_cat_hum_lo", "snd_cat_hum_hi"},
        {"snd_cat_scrm_lo", "snd_cat_scrm_hi"},
        {"snd_cat_ooh_lo", "snd_cat_ooh_hi"},
        {"snd_cat_alrm_lo", "snd_cat_alrm_hi"},
        {"snd_cat_snrk_lo", "snd_cat_snrk_hi"},
        {"snd_cat_whis_lo", "snd_cat_whis_hi"},
    };
    for (size_t i = 0; i < sizeof(PAIRS) / sizeof(PAIRS[0]); ++i) {
        if (strcmp(key, PAIRS[i][0]) == 0) {
            return PAIRS[i][1];
        }
        if (strcmp(key, PAIRS[i][1]) == 0) {
            return PAIRS[i][0];
        }
    }
    return nullptr;
}

bool configUpdateAudioMoodMasks(Preferences& prefs, uint16_t quiet, uint16_t mid, uint16_t full,
                                uint16_t awakeplus) {
    configWriteWindowExpectHeld("configUpdateAudioMoodMasks");
    // Each mask held to its own Setting's check (include/config_settings.h),
    // the one POST /api/audio/mood-map and the Console apply before here.
    const struct {
        const char* name;
        uint16_t value;
    } masks[] = {{"quiet", quiet}, {"mid", mid}, {"full", full}, {"awakeplus", awakeplus}};
    for (const auto& mask : masks) {
        const ConfigSetting* setting = audioSettingByName(mask.name, SettingDoor::AudioMoodMap);
        if (setting == nullptr || mask.value < setting->lo || mask.value > setting->hi) {
            return false;
        }
    }

    ConfigSnapshot snap = {};
    configCacheRead(&snap);

    snap.audio.snd_moodcat_quiet = quiet;
    snap.audio.snd_moodcat_mid = mid;
    snap.audio.snd_moodcat_full = full;
    snap.audio.snd_moodcat_awakeplus = awakeplus;

    if (!configSaveAudio(prefs, snap.audio)) {
        return false;
    }

    configCacheApply(snap);
    return true;
}

bool configOpenForLoad(Preferences& prefs) {
    return prefs.begin(NVS_NAMESPACE, false);
}

bool configLoad(Preferences& prefs, ConfigSnapshot* out) {
    if (out == nullptr) {
        return false;
    }

    PrefsReader reader(prefs);
    uint8_t stored = reader.schemaVersion();

    if (stored > CONFIG_SCHEMA_VERSION) {
        // Future/unknown schema (a rollback from a newer image): defaults in
        // RAM, and the store left exactly as that image wrote it. Stamping it
        // current would have the next boot read its keys as this schema's.
        configSnapshotDefaults(out);
        PA_LOG_WARN("config", "unsupported schema version %u (current=%u), resetting to defaults",
                    (unsigned)stored, (unsigned)CONFIG_SCHEMA_VERSION);
        return false;
    }

    // Perform schema migrations BEFORE deserializing (so new keys exist for deserialization)
    if (stored < 2) {
        // Schema 1 -> 2: log_level renumbered when the WARN tier was inserted.
        // Old: 1=Error 2=Info 3=Debug. New: 1=Error 2=Warn 3=Info 4=Debug.
        // Only 2 and 3 changed meaning; 1 and values already >= 4 are unaffected.
        // (log_level migration happens in-place; no key rename needed)
    }

    // Every migration write below must land before the stamp does: a stamp
    // over a migration that did not land would load those keys as defaults
    // from then on. The caller opens the store read-write for this
    // (configOpenForLoad()); a read-only handle drops every write.
    bool migrated = true;
    if (stored < 3) {
        // Schema 2 -> 3: component toggle identity rename (ADR 0033)
        migrated = migrateSchema2To3(prefs);
    }
    if (stored < 4) {
        // Schema 3 -> 4: the Dome Rotation rename (#504). After 2 -> 3, so the
        // en_dome_esc that step has just written is carried on to en_dome_rot.
        migrated = migrateSchema3To4(prefs) && migrated;
    }

    // Now that migrations are done, deserialize from the migrated NVS
    PrefsReader migratedReader(prefs);
    bool ok = configDeserialize(migratedReader, out);
    // Said out loud, like a repaired servo row: the dome's pulse set the builder
    // saved is not the one it will run, and the next save makes that permanent.
    if (configDomePulsesStoredOutOfOrder(migratedReader)) {
        PA_LOG_WARN("config",
                    "stored dome ESC pulses out of order (need min <= neutral <= max); "
                    "using %u/%u/%u us",
                    (unsigned)out->dome.dome_min_pulse_us, (unsigned)out->dome.dome_neutral_us,
                    (unsigned)out->dome.dome_max_pulse_us);
    }

    // Apply in-place schema 1->2 migration if needed. The renumber is not
    // idempotent and NVS commits each key on its own, so the schema-1 value
    // is kept under its own key first, and every attempt renumbers from that:
    // a boot cut off between the renumber and the stamp renumbers the same
    // value again rather than the renumbered one. After a failed rename it
    // stays in RAM only.
    if (stored < 2) {
        const uint8_t schema1Level = prefs.isKey(CONFIG_LOG_LEVEL_SCHEMA1_KEY)
                                         ? prefs.getUChar(CONFIG_LOG_LEVEL_SCHEMA1_KEY, 0)
                                         : out->system.logLevel;
        out->system.logLevel =
            (schema1Level == 2 || schema1Level == 3) ? schema1Level + 1 : schema1Level;
        if (out->system.logLevel != schema1Level) {
            migrated = migrated &&
                       (prefs.isKey(CONFIG_LOG_LEVEL_SCHEMA1_KEY) ||
                        prefs.putUChar(CONFIG_LOG_LEVEL_SCHEMA1_KEY, schema1Level) > 0) &&
                       prefs.putUChar("log_level", out->system.logLevel) > 0;
        }
    }

    // A marker key rather than a schema bump: an image from before #389 resets
    // to defaults on a schema it does not know, and ignores an unknown key.
    if (ok && !prefs.isKey(CONFIG_RC_SINGLE_LABELS_KEY)) {
        persistSingleSbusLabelCarry(&out->system);
    }

    if (stored < CONFIG_SCHEMA_VERSION) {
        // Migration landed: stamp current version so next boot is clean.
        if (migrated && prefs.putUChar(CONFIG_SCHEMA_VERSION_KEY, CONFIG_SCHEMA_VERSION) > 0) {
            // Read only while the schema is below 2, so a removal that fails
            // leaves a key nothing reads.
            if (prefs.isKey(CONFIG_LOG_LEVEL_SCHEMA1_KEY)) {
                prefs.remove(CONFIG_LOG_LEVEL_SCHEMA1_KEY);
            }
            PA_LOG_INFO("config", "schema migrated %u -> %u",
                        (unsigned)stored, (unsigned)CONFIG_SCHEMA_VERSION);
        } else {
            PA_LOG_WARN("config", "schema migration %u -> %u not saved; it runs again next boot",
                        (unsigned)stored, (unsigned)CONFIG_SCHEMA_VERSION);
        }
    }

    return ok;
}


void configLoadServoOutputs(Preferences& prefs, ServoOutputRepairReport* report) {
    PrefsReader reader(prefs);
    // Deserialised straight into the live table rather than through a caller's
    // local. ServoOutputTable is the largest thing this schema stores and
    // loadConfigToState() runs on loopTask, whose stack is sized against a
    // measured worst-case chain (include/config.h, #250) -- so the table never
    // becomes a stack frame. Safe because this runs once, from setup(), before
    // any task that reads the table exists.
    configDeserializeServoOutputs(reader, &servoOutputCache, report, &servoLegacyNarrowingCache);
}

void configLoadRecords(Preferences& prefs) {
    PrefsReader reader(prefs);
    for (size_t i = 0; i < CONFIG_RECORD_COUNT; ++i) {
        // A repair note is one log line; each Record's fits well inside it.
        char repaired[112] = {};
        if (configRecordLoad((ConfigRecordId)i, reader, repaired, sizeof(repaired))) {
            PA_LOG_WARN("config", "%s", repaired);
        }
    }
}

// Remove each key that is there. False when a removal that was asked for did
// not happen - Preferences::remove() reports nvs_erase_key()'s answer - so the
// caller can say the save failed rather than claim keys gone that are not.
static bool removeKeys(Preferences& prefs, const char* const* keys, size_t count) {
    bool ok = true;
    for (size_t k = 0; k < count; ++k) {
        if (prefs.isKey(keys[k]) && !prefs.remove(keys[k])) {
            ok = false;
        }
    }
    return ok;
}

bool configSaveServoOutputs(Preferences& prefs) {
    configWriteWindowExpectHeld("configSaveServoOutputs");
    PrefsWriter writer(prefs);
    const uint8_t count = configCacheServoOutputCount();
    bool ok = configSerializeServoOutputCount(count, writer);
    for (uint8_t i = 0; i < count; ++i) {
        // A row at a time under the cache lock: no whole-table copy on this
        // caller's stack, and no critical section held across an NVS write.
        ServoOutputRow row = {};
        if (!configCacheReadServoOutput(i, &row)) {
            continue;
        }
        ok = configSerializeServoOutputRow(i, row, writer) && ok;
    }

    // The contract half of #345: once the rows are safely down, the five fixed
    // key sets they replaced stop existing in NVS as well as in the schema.
    //
    // Both guards are load-bearing, because this is the one irreversible step
    // in the whole migration. `ok` says every row write landed, so a failed
    // save leaves the old keys exactly where they were and the next attempt can
    // still cross the bridge -- and that sentence is only true because
    // PrefsWriter::writeStr() reports a putString() that returned 0 for a
    // non-empty value as a failure (src/config_nvsio.cpp, #375). It used to
    // return true unconditionally, and this removal ran on top of a row that
    // had never reached flash. `count` says the live table has rows at all: a
    // save that ran before configLoadServoOutputs() would be writing an empty
    // table over a builder's calibration, and removing the keys on top of that
    // is how the calibration would be lost rather than merely unloaded.
    //
    // A set the band narrowed on the way in is kept, whatever else this save
    // did, until the builder saves that Output (#417): its keys are the only
    // record left of the numbers `main` drove to, and GET /api/servo/outputs
    // reads them back from findLegacyNarrowing() on every boot until then.
    //
    // A removal that fails is a failed save. The keys it left are still read
    // on the next boot, and a caller told "saved" would have no reason to try
    // again.
    if (ok && count > 0) {
        uint8_t keep;
        taskENTER_CRITICAL(&configCacheMux);
        keep = servoLegacyNarrowingCache.sets;
        taskEXIT_CRITICAL(&configCacheMux);
        for (size_t i = 0; i < SERVO_LEGACY_FIELD_SET_COUNT; ++i) {
            if ((keep & (1u << i)) != 0) {
                continue;
            }
            const ServoLegacyFieldSet& set = SERVO_LEGACY_FIELD_SETS[i];
            const char* const keys[] = {set.nvsOpenKey, set.nvsCloseKey, set.nvsTypeKey};
            ok = removeKeys(prefs, keys, sizeof(keys) / sizeof(keys[0])) && ok;
        }
    }
    return ok;
}

// The sequence dwell ServoConfig no longer carries (#362). Its only reader was
// the body routine state machine #354 deleted, so nothing on this controller
// will ever read these again, and a key nobody reads is an NVS entry spent on
// nothing. Removed after a save that landed, on the reasoning #345 used for the
// fixed servo key sets: the removal needs no schema bump because it has nothing
// to migrate, and it is idempotent - a controller that never had the keys, or
// has already lost them, finds nothing to remove.
static bool removeRetiredServoKeys(Preferences& prefs) {
    static const char* const kRetired[] = {"seq_op", "seq_cl"};
    return removeKeys(prefs, kRetired, sizeof(kRetired) / sizeof(kRetired[0]));
}

// The one lit wire and its LED count (#413). adoptRetiredAuxLedKeys() has read
// them onto the row they named, and a key nobody reads is an NVS entry spent on
// nothing; removing them is also what stops that adoption running again.
//
// Here, after the snapshot, and not beside the fixed servo sets in
// configSaveServoOutputs(): the adoption has two halves, and the second - the
// wired tick the loader sets on the lit Output, since `main` drove its strip
// from these keys alone (#417) - lives in SystemConfig, which this save is the
// one to write. Removed before it landed, a save that failed on the snapshot
// would leave a Light Type on the row and no tick anywhere, and the strip dark.
// Every caller runs this only after configSaveServoOutputs() succeeded, so the
// row half is down too.
static bool removeRetiredLightKeys(Preferences& prefs) {
    static const char* const kRetired[] = {NVS_KEY_RETIRED_AUX_LED_PIN,
                                           NVS_KEY_RETIRED_AUX_LED_COUNT};
    return removeKeys(prefs, kRetired, sizeof(kRetired) / sizeof(kRetired[0]));
}

bool configSave(Preferences& prefs, const ConfigSnapshot& snapshot) {
    configWriteWindowExpectHeld("configSave");
    PrefsWriter writer(prefs);
    bool ok = configSerialize(snapshot, writer);
    if (ok) {
        // Saved by this image: #389's single-SBUS labels already (configLoad()).
        // A marker that does not land fails the save: the next load would
        // carry this image's labels a second time (#483).
        ok = prefs.putBool(CONFIG_RC_SINGLE_LABELS_KEY, true) > 0;
        ok = removeRetiredServoKeys(prefs) && ok;
        ok = removeRetiredLightKeys(prefs) && ok;
    }
    return ok;
}

bool configPersist(const ConfigSnapshot& snapshot, const ConfigSaveExtras& extras) {
    Preferences prefs;
    if (!prefs.begin(NVS_NAMESPACE, false)) {
        PA_LOG_WARN("config", "config not saved: namespace did not open");
        return false;
    }
    // The order, and why it is this one: include/config_store.h, "Store-opened
    // saves". Each step runs only when every step before it landed.
    bool ok = configSaveServoOutputs(prefs);
    ok = ok && configSave(prefs, snapshot);
    if (ok && extras.records != 0) {
        PrefsWriter writer(prefs);
        ok = configRecordsSave(extras.records, writer);
    }
    prefs.end();
    return ok;
}

bool saveConfigToNvs() {
    ConfigSnapshot snap;
    configCacheRead(&snap);
    return configPersist(snap, ConfigSaveExtras{});
}

bool configPersistSystem(const SystemConfig& system) {
    Preferences prefs;
    if (!prefs.begin(NVS_NAMESPACE, false)) {
        PA_LOG_WARN("config", "system config not saved: namespace did not open");
        return false;
    }
    const bool ok = configSaveSystem(prefs, system);
    prefs.end();
    return ok;
}

bool configSaveDrive(Preferences& prefs, const DriveConfig& config) {
    configWriteWindowExpectHeld("configSaveDrive");
    PrefsWriter writer(prefs);
    return configSerializeDrive(config, writer);
}

bool configSaveAudio(Preferences& prefs, const AudioConfig& config) {
    configWriteWindowExpectHeld("configSaveAudio");
    PrefsWriter writer(prefs);
    return configSerializeAudio(config, writer);
}

bool configSaveDome(Preferences& prefs, const DomeConfig& config) {
    configWriteWindowExpectHeld("configSaveDome");
    PrefsWriter writer(prefs);
    return configSerializeDome(config, writer);
}

bool configSaveWifi(Preferences& prefs, const WifiConfig& config) {
    configWriteWindowExpectHeld("configSaveWifi");
    PrefsWriter writer(prefs);
    return configSerializeWifi(config, writer);
}

bool configSaveSystem(Preferences& prefs, const SystemConfig& config) {
    configWriteWindowExpectHeld("configSaveSystem");
    PrefsWriter writer(prefs);
    bool ok = configSerializeSystem(config, writer);

    // What this image saves already carries #389's single-SBUS labels: the
    // next load must not carry them across again.
    if (ok) {
        ok = prefs.putBool(CONFIG_RC_SINGLE_LABELS_KEY, true) > 0;
    }

    // Mark RC config dirty for RcInputTask rebuild
    if (ok) {
        taskENTER_CRITICAL(&robotStateMux);
        robotState.rcConfigDirty = true;
        taskEXIT_CRITICAL(&robotStateMux);
    }

    return ok;
}
