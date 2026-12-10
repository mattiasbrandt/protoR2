// =============================================================================
// src/web/api_config.cpp
//
// Config API endpoints
//   GET  /api/config  - current persisted runtime config snapshot
//   POST /api/config  - update config fields and persist to NVS
//   GET  /api/rc/map  - current RC binding map
//   POST /api/rc/map  - replace the RC binding map
//   POST /api/wifi    - stage Device WiFi Settings
//
// All written against the project-owned WebRequest seam (ADR 0021) and bound
// by the seam route table. The write paths go through the ADR 0011 apply cores
// unchanged; the only coupling this file cuts is to the request object.
//
// Notes:
// - This route is the sole web entrypoint for config writes.
// - Hardware access is not performed here; values are validated, written to
//   the config cache, and persisted through the config store's saves
//   (configPersist(), configPersistSystem()).
// =============================================================================

#include "api_config.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <ctype.h>
#include <string.h>

#include "api_config_apply.h"
#include "api_config_snapshot.h"
#include "api_json_response.h"
#include "api_rc_map_apply.h"
#include "rc_map_rules.h"  // what the droid would read of a stored map
#include "rc_map_store.h"  // rcTriggerSlotsCopy(), rcMapReadAxes()
#include "api_status.h"  // captureServoOutputCommanded(), shared with the Console
#include "api_wifi_apply.h"
#include "board_outputs.h"  // BOARD_OUTPUTS, boardComponentLabel() - one label source
#include "board_output_enabled.h"  // BOARD_OUTPUTS indices, which configCacheOutputIsWired() takes
#include "web_param_source.h"
#include "web_request_scratch.h"
#include "dome_rotation_member.h"  // domeRotationActiveMember() - the Dome Rotation product bound at boot
#include "drive_foot_member.h"  // driveActiveFootDriveMember() - the Foot Drive bound at boot
#include "drive_speed_preset.h"
#include "audio_task.h"
#include "commanded_modes.h"
#include "component_registry.h"
#include "config.h"
#include "config_store.h"
#include "config_cache.h"
#include "config_records.h"  // every Record's GET answer and its merge
#include "config_settings.h"  // every Setting's GET path, and its value
#include "config_write_lock.h"  // this file implements the config Write Window
#include "console_config_fields.h"  // kComponentToggleFields - the boot mask's bit order
#include "logging.h"
#include "robot_state.h"
#include "seq_store_index.h"   // Learned Sequence names accepted for RC binding
#include "sequence_bulk_centre.h"  // SEQ_CADENCE_FLOOR_MS - the dome's figure, the floor's default
#include "servo_component_helpers.h"
#include "aux_led.h"  // auxLedWireAtStart() - what each wire carried at start
#include "output_wire.h"  // outputWirePinKeptForLight() - whether that was a Light Type
#include "servo_backend.h"  // kServoBackendPca9685RegistryId - the expander's product id
#include "servo_task.h"  // servoTaskWiredAtStart(), servoTaskDrivesOutput() - what the droid started with
#include "web_server.h"

static const char* TAG = "WebServer";

namespace {

const char* wifiModeToString(WifiMode mode) {
    switch (mode) {
        case WifiMode::STANDALONE_AP:
            return "standalone_ap";
        case WifiMode::CLIENT:
        default:
            return "client";
    }
}

bool rcMapBindingIsMapped(const RcBindingConfig& binding) {
    return binding.source != RC_BINDING_NONE &&
           rcBindingChannelIsValid(binding.source, binding.channel);
}

bool rcMapTriggerIsMapped(const RcTriggerBinding& binding) {
    return binding.source != RC_BINDING_NONE && binding.target != ROBOT_ACTION_NONE &&
           rcBindingChannelIsValid(binding.source, binding.channel);
}

JsonObject rcMapAppendEntry(JsonArray map, RcBindingSource source, uint8_t channel,
                            RobotActionId action, const char* payload) {
    JsonObject item = map.add<JsonObject>();
    item["source"] = rcBindingSourceToString(source);
    item["channel"] = channel;
    item["action"] = robotActionIdToString(action);
    if (payload != nullptr && payload[0] != '\0') {
        item["payload"] = payload;
    }
    return item;
}

// An entry the droid does not read: "read": false, and the refusal a save
// would give it, as data (the keys of POST /api/rc/map's own refusals).
void rcMapMarkUnread(JsonObject item, const RcRuleVerdict& verdict) {
    if (verdict.ok()) {
        return;
    }
    item["read"] = false;
    item["field"] = verdict.field;
    item["reason"] = applyRefusalReasonToken(verdict.reason);
    char accepts[APPLY_REFUSAL_ACCEPTS_MAX] = {};
    if (rcRuleFormatAccepts(verdict, accepts, sizeof(accepts))) {
        item["accepts"] = accepts;
    }
}

}  // namespace
bool populateRcMapJson(JsonDocument& doc, const ConfigSnapshot& snap) {
    doc.clear();
    doc["mode"] = rcInputModeToString(snap.system.rc_input_mode);

    JsonArray map = doc["map"].to<JsonArray>();

    // The axes of the group this receiver type reads, and only those: where
    // that group is unmapped an axis shows unbound, even when the other group
    // holds a binding, because the droid moves nothing from it (ADR 0070,
    // amended 2026-10-10).
    RcBindingConfig driveSpeed;
    RcBindingConfig driveSteer;
    RcBindingConfig domeSpeed;
    rcMapReadAxes(snap.system, snap.system.rc_input_mode, &driveSpeed, &driveSteer, &domeSpeed);

    // An entry the droid does not read says so and why (rcStoredMapWhy()),
    // so a page never posts a refused one back into a map the droid then
    // refuses whole (ADR 0070).
    const RcInputMode type = snap.system.rc_input_mode;
    RcTriggerBinding slots[RC_TRIGGER_SLOT_COUNT];
    const size_t slotCount = rcTriggerSlotsCopy(snap.system, slots, RC_TRIGGER_SLOT_COUNT);
    const RcStoredMap stored = {driveSpeed, driveSteer, domeSpeed, slots, slotCount};

    if (rcMapBindingIsMapped(driveSpeed)) {
        rcMapMarkUnread(rcMapAppendEntry(map, driveSpeed.source, driveSpeed.channel, DRIVE_ACTION_SPEED, nullptr),
                        rcStoredMapWhy(stored, type, kRcStoredDriveSpeedBit));
    }
    if (rcMapBindingIsMapped(driveSteer)) {
        rcMapMarkUnread(rcMapAppendEntry(map, driveSteer.source, driveSteer.channel, DRIVE_ACTION_STEER, nullptr),
                        rcStoredMapWhy(stored, type, kRcStoredDriveSteerBit));
    }
    if (rcMapBindingIsMapped(domeSpeed)) {
        rcMapMarkUnread(rcMapAppendEntry(map, domeSpeed.source, domeSpeed.channel, DOME_ACTION_SPEED, nullptr),
                        rcStoredMapWhy(stored, type, kRcStoredDomeSpeedBit));
    }

    for (size_t i = 0; i < slotCount; ++i) {
        const RcTriggerBinding& binding = slots[i];
        if (!rcMapTriggerIsMapped(binding)) {
            continue;
        }
        JsonObject item = rcMapAppendEntry(map, binding.source, binding.channel, binding.target,
                                           binding.marcduinoPayload);
        if (rcBindingSourceIsDroidCondition(binding.source)) {
            item["threshold"] = rcReactionThreshold(binding);
            item["quietS"] = rcReactionQuietS(binding);
        }
        rcMapMarkUnread(item, rcStoredMapWhy(stored, type, rcStoredCueBit(i)));
    }

    JsonObject capacity = doc["capacity"].to<JsonObject>();
    capacity["total"] = kRcMapMaxEntries;
    capacity["used"] = map.size();

    // Which RC Receivers this map may bind, which of them the drive may use,
    // and which carry a cue: the rules' own answer, so the page offers what a
    // save takes.
    JsonObject receivers = doc["receivers"].to<JsonObject>();
    const struct {
        const char* key;
        RcMapReceiverUse use;
    } uses[] = {{"read", RcMapReceiverUse::Read}, {"drive", RcMapReceiverUse::Drive},
                {"cues", RcMapReceiverUse::Cue}};
    for (const auto& use : uses) {
        JsonArray list = receivers[use.key].to<JsonArray>();
        RcBindingSource sources[3] = {};
        const size_t count = rcMapReceivers(type, use.use, sources, 3);
        for (size_t i = 0; i < count && i < 3; ++i) {
            list.add(rcBindingSourceToString(sources[i]));
        }
    }
    return !doc.overflowed();
}

// A component's Board Component Label on the running board (ADR 0033), or
// nullptr where this board declares none. The lookup is boardComponentLabel()
// (include/board_outputs.h), over include/component_labels.inc - the same one
// every Output's name is read through, so a label this answer reports and the
// word POST /api/servo and the Console take for it cannot disagree.
const char* getComponentLabel(const char* componentName) {
    return boardComponentLabel(runningBoardName(), componentName);
}

// The slot a dotted GET path names, made on the way: every key but the last
// is an object. Keys are copied - the pool keeps one copy of each - because a
// key cut out of a longer literal cannot be linked by length.
JsonVariant getShapeSlot(JsonObject root, const char* dotted) {
    JsonObject parent = root;
    const char* cursor = dotted;
    for (;;) {
        const char* dot = strchr(cursor, '.');
        const size_t span = dot != nullptr ? (size_t)(dot - cursor) : strlen(cursor);
        char key[24] = {};
        memcpy(key, cursor, span < sizeof(key) ? span : sizeof(key) - 1);
        if (dot == nullptr) {
            return parent[key].to<JsonVariant>();  // made now, while `key` lives
        }
        JsonObject next = parent[key].as<JsonObject>();
        parent = next.isNull() ? parent[key].to<JsonObject>() : next;
        cursor = dot + 1;
    }
}

// Each Component Toggle's Board Component Label, beside its `enabled`. A label
// is a reading, not a Setting, so it is named here rather than declared.
struct ComponentLabel {
    const char* key;        // under "components"
    const char* component;  // its key in include/component_labels.inc
};

constexpr ComponentLabel kComponentLabels[] = {
    {"domeRotation", "enable_dome_esc"}, {"rcCh1", "enable_rc_ch1"}, {"rcCh2", "enable_rc_ch2"},
    {"rcCh3", "enable_rc_ch3"},          {"rcCh4", "enable_rc_ch4"}, {"rcCh5", "enable_rc_ch5"},
    {"rcCh6", "enable_rc_ch6"},          {"drive", "enable_drive"},  {"audio", "enable_audio"},
    {"protoR2link", "enable_protor2link"},
};

//-----------------------------------------------------------------------------
// populateConfigJson()
//
// Pure function - no global state, no FreeRTOS. Accepts a snapshot produced by
// captureConfigSnapshot() and builds the ArduinoJson document. Every droid
// Setting is written at its GET path by its declaration
// (include/config_settings.h), which is also where POST reads it back, so the
// two cannot drift (ADR 0068). An Output's wired tick has no path here: it is
// read whole from its row on GET /api/servo/outputs and written back the same
// way. Returns false only if the JsonDocument overflows.
// -----------------------------------------------------------------------------
bool populateConfigJson(JsonDocument& doc, const ConfigSnapshot& snap) {
    doc.clear();
    JsonObject root = doc.to<JsonObject>();

    for (size_t i = 0; i < configSettingCount(); ++i) {
        const ConfigSetting& setting = configSettingAt(i);
        if (setting.path == nullptr) {
            continue;
        }
        char text[24] = {};
        switch (setting.rule) {
            case SettingRule::Bool:
                getShapeSlot(root, setting.path).set(configSettingNumber(setting, snap) != 0);
                break;
            case SettingRule::Range:
                getShapeSlot(root, setting.path).set(configSettingNumber(setting, snap));
                break;
            case SettingRule::Member:
                // The Component Member, as its Component Registry id, so a
                // picker never carries its own copy of the numbering (ADR
                // 0042). Absent when the stored value names nothing this image
                // knows, which is the one case where an id would have to be
                // invented. This is the SAVED choice: what the droid is
                // actually playing through until it reboots is
                // `activeMember`, added in sendConfigSnapshot().
                configSettingFormat(setting, snap, text, sizeof(text));
                if (text[0] != '\0') {
                    getShapeSlot(root, setting.path).set(text);  // char[]: copied
                }
                break;
            case SettingRule::Words:
            case SettingRule::Ipv4:
            case SettingRule::SequenceName:
            default:
                configSettingFormat(setting, snap, text, sizeof(text));
                getShapeSlot(root, setting.path).set(text);  // char[]: copied
                break;
        }
    }

    // Readings beside the Settings: which preset is active, whose figure the
    // Cadence Floor is, and each Component Toggle's label on the running board.
    root["drive"]["speedPreset"] = speedPresetIdToString(snap.drive.speedPresetActive);
    // "dome" while the floor is the dome's measured figure, the default, and
    // "builder" once somebody has set another. Wiring says the first is the
    // dome's and never says the second is, without holding the dome's number
    // itself (#453). Neither word says the body's has been measured: it has not
    // (include/sequence_bulk_centre.h).
    root["servo"]["cadenceFloorSource"] =
        (snap.system.cadence_floor_ms == SEQ_CADENCE_FLOOR_MS) ? "dome" : "builder";
    JsonObject components = root["components"];
    for (const ComponentLabel& entry : kComponentLabels) {
        if (const char* label = getComponentLabel(entry.component)) {
            components[entry.key]["label"] = label;
        }
    }

    // Device WiFi Settings (ADR 0015): password-safe read shape only. The
    // "pendingApply" flag (active-vs-pending for a Staged Network Switch) and
    // "networkRecovery" flag (was Network Recovery Mode the posture actually
    // entered at boot) are runtime state, not part of this
    // pure snapshot - the caller adds them after calling populateConfigJson().
    WifiConfigView wifiView = wifiConfigToView(snap.wifi);
    JsonObject wifi = doc["wifi"].to<JsonObject>();
    wifi["provisioned"] = wifiView.provisioned;
    wifi["mode"] = wifiModeToString(wifiView.mode);
    wifi["staSsid"] = wifiView.sta_ssid;
    wifi["staPasswordSet"] = wifiView.sta_password_set;
    wifi["apSsid"] = wifiView.ap_ssid;
    wifi["apPasswordSet"] = wifiView.ap_password_set;

    return !doc.overflowed();
}

namespace {

// The active Component Members of the families read once at start: the sound
// module AudioTask actually bound at boot, and the body servo controller
// ServoTask runs (#444), as against the saved choices populateConfigJson()
// reports. Each pair differs exactly while a member change is staged and the
// droid has not rebooted, which is the state an operator surface has to be
// able to show.
//
// Out here rather than in populateConfigJson(): the boot-latched value is
// runtime state a pure snapshot serializer cannot see.
void addActiveMemberFields(JsonDocument& doc) {
    JsonObject components = doc["components"];
    if (components.isNull()) {
        return;
    }
    const ComponentPartEntry* sound = componentPartByValue(configCacheReadActiveSoundMember());
    if (sound != nullptr) {
        components["audio"]["activeMember"] = sound->id;
        // Whether that module mixes, from its registry row, the one
        // declaration of its bits: what the Rehearsal reads to warn that a
        // Background Track will not play (ADR 0054, data/seq_rehearsal.js).
        components["audio"]["activeMixes"] =
            (sound->capabilities & AudioDriver::AUDIO_CAP_MIXES) != 0;
    }
    const ComponentPartEntry* bodyServo =
        componentPartByValue(configCacheReadActiveBodyServoMember());
    if (bodyServo != nullptr) {
        components["bodyServo"]["activeMember"] = bodyServo->id;
    }
#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC || PA_CAP_DRIVE_BACKEND_SABERTOOTH
    // The Foot Drive DriveTask runs since the boot (#543), beside the saved
    // components.footDrive.member. Only an image with a Foot Drive member
    // setting has one to report.
    const ComponentPartEntry* footDrive = driveActiveFootDriveMember().part;
    if (footDrive != nullptr) {
        components["footDrive"]["activeMember"] = footDrive->id;
    }
#endif
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
    // The Dome Rotation product the Dome Rotation task runs since the boot
    // (#572), beside the saved components.domeRotation.member, and the way
    // that boot wired it, beside the saved components.domeRotation.protocol
    // (#607): the protocol of the row it bound, `rc_pwm` for the ISDT ESC70
    // and for the SyRen 10 on the dome pin, `de_packet_serial` for the SyRen
    // sharing the Sabertooth's wire. Saved and running differ after a reboot
    // that is still to come, and where a SyRen 10 was stored on the shared
    // wire beside a Foot Drive that cannot carry it or at a baud it cannot
    // hear, which boots it on the dome pin (domeRotationBindMember()); why is
    // addDomeRotationFallbackFields()'s to say. Only an image with the member
    // setting has one to report.
    const ActiveDomeRotationMember& domeRotation = domeRotationActiveMember();
    if (domeRotation.part != nullptr) {
        components["domeRotation"]["activeMember"] = domeRotation.part->id;
        components["domeRotation"]["activeProtocol"] = domeRotation.profile->protocol;
    }
#endif
}

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
// Why a SyRen 10 stored sharing the Sabertooth's wire runs on the dome pin
// (#614), as the pair rule's word (kSyrenSharedWireWords): `activeFallback`,
// the verdict the boot took (domeRotationBootFallback()), beside
// activeProtocol, and `fallback`, the same rule over the saved Settings in
// `saved` (syrenStoredPairVerdict(), as configApply() asks it), beside
// protocol. Each is absent when it is ok. A page tells "the pair the droid
// cannot run, still saved" (the two equal: no restart would change the wire)
// from "fixed, a restart owed" (fallback gone) with these and holds no copy of
// the rule. Both are readings, ignored when a GET answer is posted back.
void addDomeRotationFallbackFields(JsonDocument& doc, const SystemConfig& saved) {
    JsonObject components = doc["components"];
    if (components.isNull()) {
        return;
    }
    if (const char* booted = syrenSharedWireWord(domeRotationBootFallback())) {
        components["domeRotation"]["activeFallback"] = booted;
    }
    if (const char* stored = syrenSharedWireWord(syrenStoredPairVerdict(saved))) {
        components["domeRotation"]["fallback"] = stored;
    }
}
#endif

// -----------------------------------------------------------------------------
// addActiveFields()
// What the droid STARTED with, for every key that is read once at start: the
// Component Toggles (ADR 0027) and the RC Receiver mode. A surface that says a
// saved change is still waiting compares these against the saved values beside
// them - never against what it happened to read first, which a page reload
// resets to the saved value and so reports nothing waiting while the droid
// still runs the old setting (#371).
//
// Both come from the boot projections setup() already publishes
// (configCacheSetActiveComponentToggles(), configCacheSetActiveRcInput()), so
// this costs no resident byte. The toggles go out as the list of ids switched
// on at start, not as a flag on every entry: one list of the ones that are on
// is about half the bytes of fifteen "activeEnabled" fields, on a payload every
// page load reads.
//
// The id is the payload's own component key: the param name without its
// "enable" and with the first letter lowered (enableDomeRotation ->
// domeRotation), so the list names exactly the entries under "components" and
// nothing keeps a second spelling of them. An Output's tick is left out for the same reason: an Output
// is not under "components" but on its row (ADR 0068), and a page reads what
// it was first reported with from there.
// -----------------------------------------------------------------------------
void addActiveFields(JsonDocument& doc) {
    static constexpr char kPrefix[] = "enable";
    constexpr size_t kPrefixLen = sizeof(kPrefix) - 1;

    JsonArray toggles = doc["activeToggles"].to<JsonArray>();
    for (size_t i = 0; i < kComponentToggleFieldCount; ++i) {
        if (!configCacheReadActiveComponentToggle(i)) {
            continue;
        }
        const char* param = kComponentToggleFields[i].paramKey;
        const size_t len = strlen(param);
        // A mutable array, so ArduinoJson copies it rather than keeping a
        // pointer into a buffer that is gone by the time the document
        // serializes (the rule each Record's GET answer relies on too).
        char id[24] = {};
        if (strncmp(param, kPrefix, kPrefixLen) != 0 || len <= kPrefixLen ||
            len - kPrefixLen >= sizeof(id)) {
            continue;
        }
        memcpy(id, param + kPrefixLen, len - kPrefixLen);
        id[0] = (char)tolower((unsigned char)id[0]);
        if (boardOutputById(id) != nullptr) {
            continue;
        }
        toggles.add(id);
    }

    RcInputActiveConfig activeRc = {};
    configCacheReadActiveRcInput(&activeRc);
    doc["rc"]["activeInputMode"] = rcInputModeToString(static_cast<RcInputMode>(activeRc.mode));
}

// -----------------------------------------------------------------------------
// refusePartMove()
// A refused Part move as a refusal like any other (ADR 0068, second amendment):
// the act field it is about and why, so a page words it from those and never
// from the sentence. False for a move that landed or had nothing to do.
//
// A Part that is not where the move says, and a destination already full, are
// each a value fine on its own that clashes with the table as it stands:
// `conflict`. The caller that meets one is a surface whose table has changed
// since it read it. An address nothing answers at, and a Part this build does
// not model, are values the field does not take.
// -----------------------------------------------------------------------------
bool refusePartMove(ServoPartMoveOutcome outcome, ConfigCommitOutcome* commit) {
    switch (outcome) {
        case SERVO_PART_MOVED:
        case SERVO_PART_ALREADY_THERE:
            return false;
        case SERVO_PART_NOT_WHERE_STATED:
            commit->refusal = "that Part is not on the Output movePartFrom names - read the outputs "
                              "again, then move it";
            commit->refusalField = "movePartFrom";
            commit->refusalReason = ApplyRefusalReason::Conflict;
            return true;
        case SERVO_PART_OUTPUT_FULL:
            commit->refusal = "that Output already has as many Parts as it can take - move one off it "
                              "first";
            commit->refusalField = "movePartTo";
            commit->refusalReason = ApplyRefusalReason::Conflict;
            return true;
        case SERVO_PART_NO_SUCH_OUTPUT:
            commit->refusal = "no Output is addressed at movePartTo";
            commit->refusalField = "movePartTo";
            commit->refusalReason = ApplyRefusalReason::OutOfRange;
            return true;
        case SERVO_PART_NOT_A_PART:
        default:
            commit->refusal = "movePart names a Part this build does not model";
            commit->refusalField = "movePart";
            commit->refusalReason = ApplyRefusalReason::OutOfRange;
            return true;
    }
}

// -----------------------------------------------------------------------------
// addRecordFields()
// Every Record, each under its own key and in its own module's words
// (include/config_records.h). Out here with the others because a Record lives
// outside ConfigSnapshot, on its own NVS keys, so a pure snapshot serializer
// cannot see it.
// -----------------------------------------------------------------------------
void addRecordFields(JsonDocument& doc) {
    for (size_t r = 0; r < CONFIG_RECORD_COUNT; ++r) {
        const ConfigRecordId id = (ConfigRecordId)r;
        configRecordAnswer(id, doc[configRecordKey(id)].to<JsonObject>());
    }
}

// The recorded widths this write stored at a different number than it was
// sent, as rows: keyed by Output Address, each under the row key the request
// names it by and holding the number the row now has (#417, ADR 0068). The
// component band's clamp is deliberate (#286 decision 5): an MG996R cannot take
// 2200 us however it arrives, the band can narrow after the ends were recorded,
// and a type-only edit pulls the ends it did not name into the new band.
// Refusing would break a type change and throw a restored calibration away, so
// the write stands; this is what makes it not silent. Only on a write that
// clamped something, and only the write route passes a commit here, so a read
// never carries it.
void addClampedEndpointFields(JsonDocument& doc, const ConfigCommitOutcome& commit) {
    const uint32_t moved = commit.openClampedRows | commit.closeClampedRows | commit.centreClampedRows;
    if (moved == 0) {
        return;
    }
    JsonObject clamped = doc["clamped"].to<JsonObject>();
    const uint8_t count = configCacheServoOutputCount();
    for (uint8_t i = 0; i < count; ++i) {
        const uint32_t bit = (uint32_t)1u << i;
        ServoOutputRow row = {};
        if ((moved & bit) == 0 || !configCacheReadServoOutput(i, &row)) {
            continue;
        }
        // A mutable buffer, so ArduinoJson copies the key rather than keeping a
        // pointer into a frame that is gone by the time the answer serializes.
        char address[SERVO_OUTPUT_ADDRESS_STR_MAX + 1] = {};
        if (!servoOutputFormatAddress(address, sizeof(address), row.driver, row.channel)) {
            continue;
        }
        JsonObject at = clamped[address].to<JsonObject>();
        if ((commit.openClampedRows & bit) != 0) {
            at["openUs"] = row.open_us;
        }
        if ((commit.centreClampedRows & bit) != 0) {
            at["centreUs"] = row.centre_us;
        }
        if ((commit.closeClampedRows & bit) != 0) {
            at["closeUs"] = row.close_us;
        }
    }
}

// What a renamed Setting is called now, for each one the request named by an
// old name (#504, include/config_settings.h "Renamed Settings"): one sentence
// per name, the name the request used and the one to send instead. Absent on a
// request that used none, which is every request from this firmware's pages.
void addRenamedFieldWarnings(JsonDocument& doc, const ConfigApplyResult& result) {
    if (result.renamedByForm == 0 && result.renamedByPath == 0) {
        return;
    }
    JsonArray warnings = doc["warnings"].to<JsonArray>();
    for (size_t i = 0; i < renamedSettingCount(); ++i) {
        const uint32_t bit = (uint32_t)1u << i;
        const RenamedSetting& renamed = renamedSettingAt(i);
        const bool byForm = (result.renamedByForm & bit) != 0;
        if (!byForm && (result.renamedByPath & bit) == 0) {
            continue;
        }
        const ConfigSetting* setting = configSettingByForm(renamed.form);
        const char* now = byForm || setting == nullptr ? renamed.form : setting->path;
        char sentence[128];
        snprintf(sentence, sizeof(sentence),
                 "%s is now %s; the old name is accepted until the next release",
                 byForm ? renamed.oldForm : renamed.oldPath, now);
        warnings.add(sentence);  // char[], so the document copies it
    }
}

// The config snapshot response, shared by the read route and the write route's
// echo. Both must return the same shape for the same device state, so they
// build it the same way rather than twice.
//
// pendingApply, networkRecovery and the rest are added on top of
// populateConfigJson(): they are runtime state (is a Staged Network Switch
// outstanding, was Network Recovery Mode the posture actually entered at boot,
// what did the droid start with) that a pure snapshot serializer cannot see.
void sendConfigSnapshot(WebRequest& req, const ConfigSnapshot& snap,
                        const ConfigCommitOutcome* commit = nullptr,
                        const ConfigApplyResult* applied = nullptr) {
    JsonDocument doc;
    if (!populateConfigJson(doc, snap)) {
        webSendJsonError(req, 500, "config json build failed");
        return;
    }
    if (commit != nullptr) {
        addClampedEndpointFields(doc, *commit);
    }
    if (applied != nullptr) {
        addRenamedFieldWarnings(doc, *applied);
    }
    addActiveMemberFields(doc);
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
    addDomeRotationFallbackFields(doc, snap.system);
#endif
    addActiveFields(doc);
    addRecordFields(doc);
    WifiConfig activeWifi = {};
    configCacheReadActiveWifi(&activeWifi);
    doc["wifi"]["pendingApply"] = wifiConfigsDiffer(snap.wifi, activeWifi);
    doc["wifi"]["networkRecovery"] = configCacheReadActiveWifiRecovery();

    // Serialized into a buffer allocated at the measured size and freed before
    // this returns (include/api_json_response.h), not into a fixed static one.
    // The payload measures ~1.3 KB on a provisioned device, but its reachable
    // worst case - every Part fitted, every string at its longest, the guided
    // run's record full - outgrew the 3,072 B static buffer this route used to
    // own, and a config read that 500s is a Configuration, Setup and Backup that
    // will not load. A static buffer sized to that worst case spends permanent
    // BSS, the scarcest budget on this target, on a case almost no droid is in
    // (operator decision, 2026-09-19 on #371). Too big for the stack either way:
    // the psychic server task has 8 KB, beside ArduinoJson's serializer frames.
    //
    // kConfigResponseCeiling is a sanity ceiling, not a size: the measured worst
    // case (test_api_config_get) is about 3.4 KB, and a payload at or past the
    // ceiling is a 500 rather than a runaway allocation.
    static constexpr size_t kConfigResponseCeiling = 6144;
    webSendJsonDocument(req, doc, kConfigResponseCeiling, TAG);
}

}  // namespace

// See include/api_config.h for the full contract.
ConfigCommitOutcome configCommitApplied(ConfigSnapshot* working, const ConfigApplyResult& result,
                                         CommandSource source) {
    ConfigCommitOutcome outcome;

    // A Part move goes first, and decides whether anything happens at all.
    // Whether the Part is where the request says can only be answered against
    // the live table, and a request that would take a Part off an Output its
    // sender never read it on must change nothing - not the move, and not the
    // fields riding beside it (#347). configWriteWindow() holds the config write
    // lock across this call, so no other writer can move the Part between this
    // answer and the write.
    if (result.partMove.requested) {
        if (refusePartMove(configCacheMoveServoOutputPart(result.partMove.move), &outcome)) {
            PA_LOG_WARN(TAG, "movePart %s refused: %s", result.partMove.move.part,
                        outcome.refusal);
            return outcome;
        }
    }

    for (size_t i = 0; i < result.applied.count; ++i) {
        PA_LOG_INFO(TAG, "%s", result.applied.lines[i]);
    }
    for (size_t i = 0; i < renamedSettingCount(); ++i) {
        const uint32_t bit = (uint32_t)1u << i;
        if (((result.renamedByForm | result.renamedByPath) & bit) != 0) {
            const RenamedSetting& renamed = renamedSettingAt(i);
            const char* used =
                (result.renamedByForm & bit) != 0 ? renamed.oldForm : renamed.oldPath;
            PA_LOG_WARN(TAG, "[CFG] %s sent as %s, its old name: accepted until the next release",
                        renamed.form, used);
        }
    }
    if (result.applied.dropped > 0) {
        PA_LOG_INFO(TAG, "[CFG] and %u more field(s) updated", (unsigned)result.applied.dropped);
    }

    // An Output's settings arrive as rows (ADR 0068) and as the capture and
    // reverse acts, and the Apply Core that validated them is pure, so this is
    // where they reach the addressed rows the firmware reads (#286, ADR 0041).
    // A pulse width the component band moved is said out loud rather than
    // quietly applied -- an MG996R output cannot take 500 us, and a builder
    // who sent it is owed the reason.
    const ServoOutputRepairReport servoOutputRepair = configCacheApplyServoOutputEdits(
        result.servoOutputs.edits, result.servoOutputs.count);
    if (servoOutputRepair.rowsRepaired > 0) {
        // 64 B rather than the boot path's 96: this frame is on the Console
        // config-write chain the stack recipe measures, and an edit can only
        // ever report the three pulse widths plus the component -- the row it
        // lands on was normalised when it was loaded, so nothing else on it can
        // newly fail. "openUs, centreUs, closeUs, component took the safe
        // default" is 58. The note truncates safely if that ever grows.
        char note[64] = {};
        servoOutputRepairNote(servoOutputRepair.firstRowMask, true, note, sizeof(note));
        PA_LOG_WARN(TAG, "servo output %u: %s - the fitted component's range does not reach it",
                    (unsigned)servoOutputRepair.firstRow, note);
    }
    outcome.openClampedRows = servoOutputRepair.openMovedRows;
    outcome.closeClampedRows = servoOutputRepair.closeMovedRows;
    outcome.centreClampedRows = servoOutputRepair.centreMovedRows;

    // Every board Output's wired tick from the Parts its row holds now, after
    // the move above and the rows' `parts` just applied - and after a row that
    // took a Part off an Output it did not name
    // (servoOutputTableEnforcePartOwnership()). The Part wins over any tick the request stated: a row's
    // `wired` is read but not written (readOutputRow()), and the form names are
    // refused (configApply()). BEFORE the system apply below, deliberately, so
    // the ticks land in the cache and in the save with everything else in one
    // pass (#411).
    configCacheTicksFollowParts(&working->system);

    // Not configCacheApply(), which keeps both: this request can state the
    // speed group and stationary, and a stated one must land. They are also
    // written at runtime by RC input on Core 1, which cannot take the config
    // write lock this commit holds, so `working` may carry a value from before
    // one landed. Whichever of them the request did not state keeps its live
    // value (#417).
    configCacheApplyKeepingLive(*working, result.speedLimitStated, result.stationaryStated);

    // What the request stated of each Record, onto its live copy. Each Record's
    // merge leaves a field the request did not state exactly as it stood: a
    // builder changing their Dome Design is not saying anything about their
    // body, and marking a step visited says nothing about whether the run has
    // ended (include/config_records.h).
    for (size_t r = 0; r < CONFIG_RECORD_COUNT; ++r) {
        configRecordMerge((ConfigRecordId)r, result.records);
    }

    // Sync stationary mode with edge detection and drive-on cue - only when the
    // request stated it. When it did not, `working` holds the value read at the
    // start of the request, and an RC toggle since (commandedSetStationary() on
    // Core 1, which keeps robotState and the cache in lockstep) would be undone
    // here and its cue replayed; the apply above has kept the live value (#417).
    if (result.stationaryStated) {
        commandedSetStationary(working->system.stationary, source);
    }

    if (result.actions.playDomeOnCue) {
        audioQueuePlaySlot(AUDIO_SLOT_SYS_DOME_ON, SRC_INTERNAL);
    }

    // Write the post-commit state back through `working` rather than out
    // through the outcome. This is the same read the outcome's own snapshot
    // used to take, at the same point in the sequence - after the cache apply
    // and after the stationary resync - so the bytes the caller renders are
    // unchanged; what goes away is the 944-B snapshot that used to ride home
    // inside ConfigCommitOutcome and be copied again into the caller's local.
    configCacheRead(working);

    // What this request changed is the Commit Step's to say; the order it
    // lands in is the store's (include/config_store.h, "Store-opened saves").
    //
    // A Record only where the request said something about it: an absent
    // Fitted Parts record is what tells the next boot that nobody has answered
    // yet, and an absent visited record that guided Setup has never been drawn
    // on this controller. Writing either on every config POST would spend that
    // distinction on a request that was about the log level.
    ConfigSaveExtras extras;
    extras.records = configRecordsStated(result.records);
    if (!configPersist(*working, extras)) {
        outcome.persisted = false;
        return outcome;
    }

    requestStatusBroadcastNow();
    outcome.persisted = true;
    return outcome;
}

// See include/api_config.h for the full contract.
ConfigWriteWindowAnswer configWriteWindow(const ConfigParamSource& params, ConfigSnapshot* working,
                                          ConfigApplyResult* result, CommandSource source,
                                          ConfigCommitOutcome* commit, ApplyRefusal* refused) {
    ConfigWriteLock lock;
    if (!lock.acquired()) {
        return ConfigWriteWindowAnswer::Busy;
    }
    configCacheRead(working);
    const bool domeEnabledBefore = working->system.enable_dome_esc;
    configApply(params, working, domeEnabledBefore, result);
    if (result->error.hasError) {
        if (refused != nullptr) {
            *refused = result->error.refusal;
        }
        return ConfigWriteWindowAnswer::Refused;
    }
    *commit = configCommitApplied(working, *result, source);
    return ConfigWriteWindowAnswer::Committed;
}

// GET /api/config - the config snapshot data/app.js fetches on every page load.
void handleConfigGet(WebRequest& req) {
    ConfigSnapshot snap;
    configCacheRead(&snap);
    sendConfigSnapshot(req, snap);
}

// GET /api/rc/map - the RC binding map the mapper page reads.
void handleRcMapGet(WebRequest& req) {
    ConfigSnapshot snap;
    configCacheRead(&snap);
    JsonDocument doc;
    if (!populateRcMapJson(doc, snap)) {
        webSendJsonError(req, 500, "rc map json build failed");
        return;
    }

    // Bounded like the config snapshot above, and for the same reasons, at
    // RC_MAP_JSON_BODY_BYTES (include/web_request_scratch.h).
    WebRequestScratch<WebScratchText<RC_MAP_JSON_BODY_BYTES>> scratch;
    if (!scratch) {
        webSendJsonError(req, 500, "request scratch unavailable");
        return;
    }
    char* body = scratch->text;
    const size_t bodySize = sizeof(scratch->text);
    if (measureJson(doc) >= bodySize) {
        webSendJsonError(req, 500, "rc map response overflow");
        return;
    }
    serializeJson(doc, body, bodySize);
    req.send(200, "application/json", body);
}

// POST /api/rc/map - replace the RC binding map.
void handleRcMapPost(WebRequest& req) {
    ConfigParamSource params = webParamSource(req);

    ConfigSnapshot working;

    // RcMapApplyResult is small (about 260 B on artoo-esp32); it shares the web
    // request scratch rather than holding a static of its own (#428).
    WebRequestScratch<RcMapApplyResult> scratch;
    if (!scratch) {
        webSendJsonError(req, 500, "request scratch unavailable");
        return;
    }
    RcMapApplyResult& result = *scratch;

    // Answers are rendered after the Write Window returns: nothing below
    // touches config state.
    RcMapCommitOutcome commit;
    const bool busy = !rcMapWriteWindow(params, &working, &result, &commit);
    if (busy) {
        webSendJsonError(req, 503, "config write busy");
        return;
    }
    if (!result.ok) {
        JsonDocument err;
        err["ok"] = false;
        err["error"] = result.errorMessage;
        // The refusal as data, the keys every settings refusal carries
        // (docs/api.md "Refusals from a settings write", ADR 0070).
        if (result.refusal.field[0] != '\0') err["field"] = result.refusal.field;
        err["reason"] = applyRefusalReasonToken(result.refusal.reason);
        if (result.refusal.accepts[0] != '\0') err["accepts"] = result.refusal.accepts;
        if (result.errorEntry.present) {
            JsonObject at = err["entry"].to<JsonObject>();
            at["source"] = result.errorEntry.source;
            at["channel"] = result.errorEntry.channel;
            at["action"] = result.errorEntry.action;
            if (result.errorEntry.payload[0] != '\0') {
                at["payload"] = result.errorEntry.payload;
            }
        }
        webSendJsonDocument(req, err, 448, TAG, 400);
        return;
    }
    if (!commit.persisted) {
        webSendJsonError(req, 500, "failed to persist config");
        return;
    }

    req.send(200, "application/json", "{\"ok\":true}");
}

// POST /api/config - the sole web entrypoint for config writes.
void handleConfigPost(WebRequest& req) {
    // A body past the route's bound is not buffered, and without this it would
    // read as a request that sent nothing: say what happened instead.
    if (req.contentLength() > kConfigPostMaxBodyBytes) {
        webSendJsonError(req, 413, "payload too large");
        return;
    }
    ConfigParamSource params = webParamSource(req);

    ConfigSnapshot working;

    // ConfigApplyResult is 2,628 B on artoo-esp32 (dominated by the
    // applied-fields log record) - too large for the server task's stack, so
    // it lives in the web request scratch (include/web_request_scratch.h), as
    // api_seq.cpp's SeqRunEvidence does. The Write Window's lock is about the
    // shared config cache and NVS, not this buffer.
    WebRequestScratch<ConfigApplyResult> scratch;
    if (!scratch) {
        webSendJsonError(req, 500, "request scratch unavailable");
        return;
    }
    ConfigApplyResult& result = *scratch;

    // configWriteWindow() leaves the post-commit snapshot in `working`.
    ConfigCommitOutcome commit = {};
    const ConfigWriteWindowAnswer answer =
        configWriteWindow(params, &working, &result, SRC_WEB_API, &commit);
    if (answer == ConfigWriteWindowAnswer::Busy) {
        webSendJsonError(req, 503, "config write busy");
        return;
    }
    if (answer == ConfigWriteWindowAnswer::Refused) {
        webSendApplyRefusal(req, 400, result.error.message, result.error.refusal);
        return;
    }
    if (commit.refusal != nullptr) {
        ApplyRefusal refusal;
        applyRefusalSet(&refusal, commit.refusalReason, commit.refusalField);
        webSendApplyRefusal(req, 409, commit.refusal, refusal);
        return;
    }
    if (!commit.persisted) {
        webSendJsonError(req, 500, "failed to persist config");
        return;
    }

    sendConfigSnapshot(req, working, &commit, &result);
}

// GET /api/servo/outputs - every live Servo Output row, the Parts each drives,
// and where each has been told to be.
//
// Both projections of the Parts destination read this one answer, so the
// part-first table and the output-first table cannot disagree about which
// Output moves which Part (ADR 0050, #347).
//
// It is also the Parts destination's bench feed: the page reads it on a short
// cadence only while Parts is on screen, which is how a commanded position
// reaches the output-first table without riding the shared /api/events stream
// that carries the estop (#318, #362).
//
// Its own route rather than more keys on /api/config, for three reasons: that
// response already runs to about 3.4 KB at its worst, and a table of
// twenty-four rows beside it would double every page load's read; the Parts surface asks
// for this far more often than a page asks for the whole config; and the
// output-first table adds columns to every row. A per-request document spends
// no BSS, which is the scarcest budget on this target
// (include/api_json_response.h).
//
// A row is copied out one at a time. That is 72 B on the web server task's frame
// per iteration, on Core 0, which is exactly the caller configCacheReadServoOutput()
// is shaped for; the real-time path asks for values instead.
void handleServoOutputsGet(WebRequest& req) {
    JsonDocument doc;
    JsonArray outputs = doc["outputs"].to<JsonArray>();
    const uint8_t count = configCacheServoOutputCount();
    for (uint8_t i = 0; i < count; ++i) {
        ServoOutputRow row = {};
        if (!configCacheReadServoOutput(i, &row)) {
            break;
        }
        JsonObject output = outputs.add<JsonObject>();
        char address[SERVO_OUTPUT_ADDRESS_STR_MAX + 1] = {};
        servoOutputFormatAddress(address, sizeof(address), row.driver, row.channel);
        output["address"] = address;
        output["name"] = servoOutputAddressName(row.driver, row.channel);

        // `id` is the Output's stored config id where the board has one, never
        // shown; the flags say what the row can save as data, so no surface
        // works it out from a form name.
        const BoardOutput* board =
            row.driver == SERVO_DRIVER_LEDC ? boardOutputOnChannel(row.channel) : nullptr;
        if (board != nullptr) {
            output["id"] = board->id;
        }
        // An Output with a wired tick can be switched off; one with none - an
        // expander's - is always wired, and says so.
        output["switchable"] = board != nullptr;
        // Whether a Light Type may go on this wire (ADR 0067): its LED count is
        // a Setting exactly there.
        output["lightCapable"] = board != nullptr && board->lightCapable;
        // The Part this Output usually carries, where the board has one
        // (include/board_outputs.h): Wiring marks it in a Part's Output picker.
        // Absent elsewhere, so a row that suggests nothing costs nothing.
        if (board != nullptr && board->suggestedPart != nullptr) {
            output["suggestedPart"] = board->suggestedPart;
        }

        // Every Setting of an Output, each by its declaration
        // (include/config_settings.h), in the shape POST /api/config takes it
        // back as a row (ADR 0068): this answer is the row door's own read.
        // The ends are directional as they are stored: `openUs` is whichever
        // end the builder recorded as open, larger or smaller than `closeUs`,
        // because a reversed linkage is open < close and there is no invert
        // flag anywhere (ADR 0041). `calibrated` says whether anybody has
        // measured this Output against its linkage - what test sweep needs and
        // what degrades overshoot (ADR 0052).
        for (size_t s = 0; s < outputRowSettingCount(); ++s) {
            const OutputRowSetting& setting = outputRowSettingAt(s);
            if (!outputRowSettingIsOn(setting, board)) {
                continue;
            }
            switch (setting.store) {
                case RowSettingStore::Wired:
                    output[setting.key] = board == nullptr ||
                                          configCacheOutputIsWired((size_t)(board - BOARD_OUTPUTS));
                    break;
                case RowSettingStore::Parts: {
                    JsonArray parts = output[setting.key].to<JsonArray>();
                    const uint8_t partCount = servoOutputPartCount(row);
                    for (uint8_t slot = 0; slot < partCount; ++slot) {
                        parts.add(servoOutputPartAt(row, slot));
                    }
                    break;
                }
                case RowSettingStore::Row:
                default:
                    if (setting.rule == SettingRule::Words) {
                        output[setting.key] = outputRowSettingWord(setting, row);
                    } else if (setting.rule == SettingRule::Bool) {
                        output[setting.key] = outputRowSettingNumber(setting, row) != 0;
                    } else {
                        output[setting.key] = outputRowSettingNumber(setting, row);
                    }
                    break;
            }
        }

        // The span both position marks are drawn across, and the span the
        // calibration dial opens at: the band this Output can be driven in, set
        // by the component fitted to it. Every commanded width is clamped into
        // it on the way to the pin (servoOutputClampPulse()), so neither mark
        // can fall off either end and the dial cannot offer a width the
        // firmware would refuse (ADR 0041, #364). `component` above is what
        // decides it, so the dial can say WHICH band it opened at and why.
        const ServoPulseBand band = servoComponentBand(row.component);
        output["bandLoUs"] = band.lo;
        output["bandHiUs"] = band.hi;
        // The pair `main` stored here, when the component band narrowed it on
        // the way onto this row and the builder has not saved this Output
        // since (#417). The operator's call: the band stays, and it narrows
        // visibly - so the Servos row can say what the builder's own numbers
        // were. null on every other Output.
        uint16_t narrowedOpenUs = 0;
        uint16_t narrowedCloseUs = 0;
        if (configCacheReadServoOutputNarrowedFrom(row.driver, row.channel, &narrowedOpenUs,
                                                   &narrowedCloseUs)) {
            JsonObject narrowedFrom = output["narrowedFrom"].to<JsonObject>();
            narrowedFrom["openUs"] = narrowedOpenUs;
            narrowedFrom["closeUs"] = narrowedCloseUs;
        } else {
            output["narrowedFrom"] = nullptr;
        }

        // Commanded, both: where ServoTask has told the Output to be now, and
        // where the move in progress ends. Nothing reads a servo back. null for
        // an Output with no pulse on it, rather than a zero that reads as a
        // position.
        ServoOutputCommandedSnapshot commanded = {};
        captureServoOutputCommanded(row.driver, row.channel, &commanded);
        if (commanded.pulsing) {
            output["commandedUs"] = commanded.nowUs;
            output["targetUs"] = commanded.targetUs;
        } else {
            output["commandedUs"] = nullptr;
            output["targetUs"] = nullptr;
        }
        // Whether the calibration dial has this Output, and why it has no pulse
        // when it has none (#364, ADR 0064). `held` says both firmware bounds
        // are armed; `limp` is only meaningful while `commandedUs` is null, and
        // it is what lets the surface say "went limp -- ten minutes is the most
        // a dial holds" rather than only that the pulse has gone.
        output["held"] = commanded.held;
        output["limp"] = servoLimpReasonToString(commanded.limp);
        // How many Find by Moving nudges have ended on this Output since boot
        // (#363). A run reads it before it asks for a nudge and knows the
        // nudge is over when it has gone up -- returned, cut short, or refused
        // -- which a "nudging" flag could not promise, since a whole nudge can
        // fall between two of the page's one-second reads. Always a number,
        // even for an Output with no pulse: a count of nothing is 0.
        output["nudgesDone"] = commanded.nudgesDone;
        // What the droid started with (#364), beside `wired`, which is the tick
        // as saved: a tick saved since is only read at the next start
        // (ADR 0027), so the two differ exactly while one waits for a restart -
        // the `member`/`activeMember` shape GET /api/config uses. `driven`
        // says whether ServoTask puts servo pulses on it this boot, which is
        // what POST /api/servo refuses on. Both are ServoTask's boot snapshot
        // (include/servo_task.h), so no page works either out from config. An
        // expander's row has no tick, and reads as wired like `wired` above;
        // `driven` is what says whether ServoTask drives it - a Part on it at
        // start, and the expander chosen and answering (#444).
        const size_t boardIndex = board != nullptr ? (size_t)(board - BOARD_OUTPUTS) : 0;
        const ServoOutputAddress at = {row.driver, row.channel};
        output["activeWired"] = board == nullptr || servoTaskWiredAtStart(at);
        output["driven"] = servoTaskDrivesOutput(at);
        // And what was on the wire, from AuxLedTask's own start (#364): the
        // Light Type it carried, or null for a servo, and - where a light can
        // go, beside `ledCount` - its LED count. Both are read at start, so a
        // page measures a wait against these, never against its first read.
        // Absent on a row AuxLedTask never read: an expander's, or before it
        // started.
        ServoComponentType componentAtStart = SERVO_COMP_NONE;
        uint8_t ledCountAtStart = 0;
        if (board != nullptr && auxLedWireAtStart(boardIndex, &componentAtStart, &ledCountAtStart)) {
            const OutputWireInputs atStart = {false, componentAtStart};
            if (outputWirePinKeptForLight(atStart, boardIndex)) {
                output["activeLight"] = servoCompTypeToString(componentAtStart);
            } else {
                output["activeLight"] = nullptr;
            }
            if (board->lightCapable) {
                output["activeLedCount"] = ledCountAtStart;
            }
        }
    }
    // A sanity ceiling, not a buffer. The largest answer the table can give -
    // twenty-four rows at their longest address holding every Part the catalog
    // declares between them - is held under it by test_api_config_get. It was
    // 2560 B over a 1621 B answer until #362 gave every row its band and its
    // commanded position, 67 B a row; 4096 over 3229 B until #363 added the
    // nudge count, 15 B a row; and 4096 over 3589 B until #364 added the seven
    // fields the calibration dial reads, 109 B a row, taking the same answer to
    // 6209 B. Raised to 8192 for that, deliberately and once: it is a bound on
    // a per-request malloc, so the spend is transient rather than BSS, and 8192
    // leaves the same kind of headroom 4096 left over 3589. `narrowedFrom`
    // (#417) took the measured answer to 6800 B, and 6920 B with a pair on all
    // five rows that can carry one. The row became the one place an Output is
    // read (ADR 0068, #423): its wired tick, what it can save, its light's LED
    // count and its Motion Profile and boot behaviour took the answer to
    // 9536 B, about 9660 B with those five pairs. Raised to 12288 for that, on
    // the same reasoning as 8192: a per-request bound, not BSS. What the droid
    // started with (#364), `activeWired` and `driven`, adds 33-35 B a row -
    // about 10.4 KB on the twenty-four, still under it - and its Output
    // Release time (#443), `"release":0,` to `"release":60000,`, 12-16 B a
    // row: about 10.8 KB at the most, still under it.
    //
    // What that worst case is NOT is what most controllers send: the five
    // LEDC outputs answer in 1948 B (1219 B before #423), and that is what the
    // Parts page's one-second bench feed carries. A fitted PCA9685 (#444) makes
    // it twenty-one rows, about 8 KB a second on that feed - the moment to ask
    // whether calibration fields belong on a feed that repeats them every
    // second; they change only when somebody edits one (#364).
    //
    // The expander itself, when it is this boot's body servo controller: its
    // address, the span of Outputs it owns and whether it is answering - the
    // three facts the reference project's boot report gives (#444). Here, on
    // the route that carries its Outputs, and not on GET /api/identity, whose
    // answer is bounded with 18 B to spare (include/api_identity.h). null when
    // the board's GPIO is the only member running.
    const ServoExpanderFacts expander = servoTaskExpanderFacts();
    if (expander.chosen) {
        JsonObject facts = doc["expander"].to<JsonObject>();
        facts["product"] = kServoBackendPca9685RegistryId;
        char address[5] = {};  // "0x40"
        snprintf(address, sizeof(address), "0x%02X", (unsigned)expander.address);
        facts["address"] = address;
        facts["outputs"] = PCA9685_OUTPUT_SPAN;
        facts["answering"] = expander.answering;
    } else {
        doc["expander"] = nullptr;
    }
    webSendJsonDocument(req, doc, 12288, TAG);
}

// POST /api/wifi - stage Device WiFi Settings (ADR 0015 Staged Network Switch).
void handleWifiPost(WebRequest& req) {
    ConfigParamSource params = webParamSource(req);

    WifiConfig working = {};

    // WifiApplyResult is small (274 B on artoo-esp32); it shares the web
    // request scratch rather than holding a static of its own (#428).
    WebRequestScratch<WifiApplyResult> scratch;
    if (!scratch) {
        webSendJsonError(req, 500, "request scratch unavailable");
        return;
    }
    WifiApplyResult& result = *scratch;

    // The Write Window shared with the Console's WiFi write (api_wifi_apply.h).
    WifiCommitOutcome commit = {};
    const bool busy = !wifiWriteWindow(params, &working, &result, &commit);
    if (busy) {
        webSendJsonError(req, 503, "config write busy");
        return;
    }
    if (!result.ok) {
        webSendApplyRefusal(req, 400, result.errorMessage, result.refusal);
        return;
    }
    if (!commit.persisted) {
        webSendJsonError(req, 500, "failed to persist wifi settings");
        return;
    }

    JsonDocument doc;
    WifiConfigView view = wifiConfigToView(commit.config);
    doc["ok"] = true;
    JsonObject wifi = doc["wifi"].to<JsonObject>();
    wifi["provisioned"] = view.provisioned;
    wifi["mode"] = wifiModeToString(view.mode);
    wifi["staSsid"] = view.sta_ssid;
    wifi["staPasswordSet"] = view.sta_password_set;
    wifi["apSsid"] = view.ap_ssid;
    wifi["apPasswordSet"] = view.ap_password_set;
    wifi["pendingApply"] = commit.pendingApply;
    wifi["networkRecovery"] = commit.networkRecovery;

    char payload[512];
    serializeJson(doc, payload, sizeof(payload));
    req.send(200, "application/json", payload);
}
