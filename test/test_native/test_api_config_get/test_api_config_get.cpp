// =============================================================================
// test/test_native/test_api_config_get/test_api_config_get.cpp
//
// Native unit tests for GET /api/config through the WebRequest seam's
// host-test backend (ADR 0021).
//
// test_api_config_json covers populateConfigJson() as a pure function. What is
// only true of the handler is covered here: the two runtime-state fields it
// adds on top of the pure snapshot, and that the bounded response buffer holds
// a worst-case config instead of truncating it.
// =============================================================================
#include <ArduinoJson.h>
#include <unity.h>

#include <cstdint>
#include <cstring>
#include <string>

#include "api_config.h"
#include "config_cache.h"
#include "config_nvsio.h"
#include "config_serializer.h"
#include "board_output_enabled.h"
#include "console_config_fields.h"
#include "dome_rotation_member.h"  // domeRotationBindMember() - the boot's SyRen 10 fallback
#include "droid_build.h"
#include "drive_backend.h"  // kHoverboardRegistryId, kSabertoothRegistryId
#include "drive_foot_member.h"  // driveBindFootDriveMember() - the Foot Drive the pair rule reads
#include "aux_led_test_hooks.h"  // AuxLedTask's start snapshot, which the native build stubs
#include "servo_task_test_hooks.h"  // ServoTask's boot snapshot, which the native build stubs
#include "web_request_test_backend.h"
#include "../../../test/stubs/config/servo_output_table_writer.h"

namespace {

ConfigSnapshot readSnapshot() {
    ConfigSnapshot snap = {};
    configCacheRead(&snap);
    return snap;
}

}  // namespace

void setUp() {
    ConfigSnapshot snap = {};
    configCacheReplace(snap);
    configCacheSetActiveWifi(snap.wifi);
    configCacheSetActiveWifiRecovery(false);
    g_test_servo_wired_at_start_mask = 0xFF;
    g_test_servo_driven_mask = 0xFF;
    g_test_aux_led_at_start_set = false;
}

void tearDown() {
}

void test_get_returns_config_json() {
    WebRequestTestBackend backend;
    WebRequest req(&backend);

    handleConfigGet(req);

    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
    TEST_ASSERT_EQUAL_STRING("application/json", backend.sentContentType);
    TEST_ASSERT_EQUAL_UINT(1, backend.sendCalls);
    TEST_ASSERT_FALSE(backend.sentChunked);

    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, backend.sentBody));
    TEST_ASSERT_FALSE(doc["drive"].isNull());
    TEST_ASSERT_FALSE(doc["components"].isNull());
    TEST_ASSERT_FALSE(doc["wifi"].isNull());
}

void test_pending_apply_is_false_when_staged_matches_active() {
    ConfigSnapshot snap = readSnapshot();
    configCacheSetActiveWifi(snap.wifi);
    configCacheSetActiveWifiRecovery(false);

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleConfigGet(req);

    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, backend.sentBody));
    TEST_ASSERT_FALSE(doc["wifi"]["pendingApply"].as<bool>());
    TEST_ASSERT_FALSE(doc["wifi"]["networkRecovery"].as<bool>());
}

void test_pending_apply_is_true_when_staged_differs_from_active() {
    // Stage a network switch: the persisted settings move, the active ones do
    // not. That difference is runtime state populateConfigJson() cannot see,
    // so only the handler can report it.
    ConfigSnapshot staged = readSnapshot();
    snprintf(staged.wifi.sta_ssid, sizeof(staged.wifi.sta_ssid), "%s", "bench-net");
    configCacheReplace(staged);

    WifiConfig active = {};
    configCacheSetActiveWifi(active);
    configCacheSetActiveWifiRecovery(true);

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleConfigGet(req);

    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, backend.sentBody));
    TEST_ASSERT_TRUE(doc["wifi"]["pendingApply"].as<bool>());
    TEST_ASSERT_TRUE(doc["wifi"]["networkRecovery"].as<bool>());
}

// What the droid STARTED with is reported beside what is saved (#371), from
// the boot projections rather than from the saved config: a staged toggle and
// a staged receiver mode read as saved on one side and as booted on the other,
// which is the difference every "waiting for a restart" line is drawn from.
void test_the_booted_toggles_and_receiver_differ_from_a_staged_save() {
    ConfigSnapshot booted = readSnapshot();
    booted.system.enable_drive = false;
    booted.system.enable_rc_ch1 = true;
    booted.system.rc_input_mode = RC_INPUT_STANDARD_PWM;
    configCacheReplace(booted);
    configCacheSetActiveComponentToggles(booted.system);
    configCacheSetActiveRcInput(rcInputActiveConfigFromSystem(booted.system));

    // Saved since the droid started, not started on yet.
    ConfigSnapshot staged = booted;
    staged.system.enable_drive = true;
    staged.system.enable_rc_ch1 = false;
    staged.system.rc_input_mode = RC_INPUT_SINGLE_SBUS;
    configCacheReplace(staged);

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleConfigGet(req);

    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, backend.sentBody));
    TEST_ASSERT_TRUE(doc["components"]["drive"]["enabled"].as<bool>());
    TEST_ASSERT_FALSE(doc["components"]["rcCh1"]["enabled"].as<bool>());
    TEST_ASSERT_EQUAL_STRING("single_sbus", doc["rc"]["inputMode"] | "");

    bool driveOnAtBoot = false;
    bool rcCh1OnAtBoot = false;
    for (JsonVariant id : doc["activeToggles"].as<JsonArray>()) {
        driveOnAtBoot = driveOnAtBoot || strcmp(id.as<const char*>(), "drive") == 0;
        rcCh1OnAtBoot = rcCh1OnAtBoot || strcmp(id.as<const char*>(), "rcCh1") == 0;
    }
    TEST_ASSERT_FALSE(driveOnAtBoot);
    TEST_ASSERT_TRUE(rcCh1OnAtBoot);
    TEST_ASSERT_EQUAL_STRING("standard_pwm", doc["rc"]["activeInputMode"] | "");
}

// An Output is read in one place, its row (ADR 0068): every Output this
// controller drives is on GET /api/servo/outputs with what the board prints
// beside it, its stored id, its OWN wired tick, whether a light can go on it,
// and every setting a builder saves - and none of it is on GET /api/config. An
// Output left off the rows is one no page can draw; a tick read from a
// neighbour is a wire reported live that is switched off.
void test_every_output_is_read_whole_from_its_row_and_not_from_the_config() {
    Preferences prefs;
    prefs.begin("proto", false);
    prefs.clear();
    ServoOutputRepairReport report = {};
    configLoadServoOutputs(prefs, &report);
    prefs.end();
    ConfigSnapshot snap = readSnapshot();
    snap.system.enable_aux1 = false;
    snap.system.enable_aux2 = true;
    configCacheReplace(snap);

    WebRequestTestBackend rowsBackend;
    WebRequest rowsReq(&rowsBackend);
    handleServoOutputsGet(rowsReq);
    TEST_ASSERT_EQUAL_INT(200, rowsBackend.sentCode);
    JsonDocument rows;
    TEST_ASSERT_FALSE(deserializeJson(rows, rowsBackend.sentBody));

    size_t lightCapable = 0;
    for (const BoardOutput& output : BOARD_OUTPUTS) {
        char address[SERVO_OUTPUT_ADDRESS_STR_MAX + 1] = {};
        servoOutputFormatAddress(address, sizeof(address), SERVO_DRIVER_LEDC, output.channel);
        JsonObject row;
        for (JsonObject each : rows["outputs"].as<JsonArray>()) {
            if (strcmp(each["address"] | "", address) == 0) row = each;
        }
        TEST_ASSERT_FALSE_MESSAGE(row.isNull(), address);
        TEST_ASSERT_EQUAL_STRING(output.id, row["id"] | "");
        TEST_ASSERT_TRUE(strlen(row["name"] | "") > 0);
        TEST_ASSERT_TRUE(row["switchable"] | false);
        TEST_ASSERT_EQUAL(snap.system.*BOARD_OUTPUT_ENABLED[&output - BOARD_OUTPUTS].enabled,
                          row["wired"].as<bool>());
        TEST_ASSERT_EQUAL(output.lightCapable, row["lightCapable"] | false);
        TEST_ASSERT_EQUAL(output.lightCapable, row["ledCount"].is<unsigned>());
        lightCapable += output.lightCapable ? 1 : 0;
        TEST_ASSERT_TRUE(row["throwMs"].is<unsigned>());
        TEST_ASSERT_TRUE(row["accelMs"].is<unsigned>());
        TEST_ASSERT_TRUE(row["ease"].is<const char*>());
        TEST_ASSERT_TRUE(row["release"].is<unsigned>());
        TEST_ASSERT_TRUE(row["boot"].is<const char*>());
    }
    TEST_ASSERT_EQUAL_UINT(3u, lightCapable);

    WebRequestTestBackend configBackend;
    WebRequest configReq(&configBackend);
    handleConfigGet(configReq);
    JsonDocument config;
    TEST_ASSERT_FALSE(deserializeJson(config, configBackend.sentBody));
    for (const BoardOutput& output : BOARD_OUTPUTS) {
        TEST_ASSERT_TRUE_MESSAGE(config["components"][output.id].isNull(), output.id);
    }
    TEST_ASSERT_TRUE(config["arm1OpenUs"].isNull());
}

void test_worst_case_config_fits_the_response_buffer() {
    // Every length-bounded string at capacity. If this ever overflows the
    // handler's buffer the response is a 500, not a truncated config -- assert
    // it does not overflow in the first place.
    ConfigSnapshot snap = readSnapshot();
    memset(snap.wifi.sta_ssid, 'S', sizeof(snap.wifi.sta_ssid) - 1);
    memset(snap.wifi.ap_ssid, 'A', sizeof(snap.wifi.ap_ssid) - 1);
    memset(snap.wifi.sta_password, 'P', sizeof(snap.wifi.sta_password) - 1);
    memset(snap.wifi.ap_password, 'Q', sizeof(snap.wifi.ap_password) - 1);
    memset(snap.dome.dome_wifi_peer_ip, '9', sizeof(snap.dome.dome_wifi_peer_ip) - 1);
    configCacheReplace(snap);

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleConfigGet(req);

    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, backend.sentBody));
}

// The Droid Build lives outside ConfigSnapshot on its own NVS keys, so it
// reaches this payload through the handler rather than through the pure
// snapshot serializer - which makes the handler the only place its shape, and
// its share of the bounded response buffer, can be held down.
void test_the_droid_build_reaches_the_config_payload() {
    DroidBuildConfig build = {};
    droidBuildDefaults(&build);
    TEST_ASSERT_TRUE(droidDesignChoiceSet(&build.dome, "mk4", "complex"));
    TEST_ASSERT_TRUE(droidDesignChoiceSet(&build.body, "own", ""));
    TEST_ASSERT_TRUE(droidFittedPartsFit(&build.fitted, "gripArm"));
    configRecordDroidBuildMerge(build, ~0u);

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleConfigGet(req);

    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, backend.sentBody));
    TEST_ASSERT_EQUAL_STRING("mk4", doc["droidBuild"]["domeDesign"]);
    TEST_ASSERT_EQUAL_STRING("complex", doc["droidBuild"]["domeVariant"]);
    // A mixed droid is reported as one: nothing compares the halves.
    TEST_ASSERT_EQUAL_STRING("own", doc["droidBuild"]["bodyDesign"]);
    TEST_ASSERT_EQUAL_STRING("", doc["droidBuild"]["bodyVariant"]);

    // The Parts travel as ids, never as the bit indices they are held in:
    // firmware and data/droid_parts.js ship in two separate steps, so an index
    // is the one form that could mean a different Part at each end.
    JsonArray fitted = doc["droidBuild"]["fitted"].as<JsonArray>();
    TEST_ASSERT_EQUAL_UINT32(DROID_BUILD_DEFAULT_FITTED_COUNT + 1, (uint32_t)fitted.size());
    bool sawGripArm = false;
    for (JsonVariant part : fitted) {
        if (strcmp(part.as<const char*>(), "gripArm") == 0) {
            sawGripArm = true;
        }
    }
    TEST_ASSERT_TRUE(sawGripArm);
}

// The worst case this payload can reach, measured rather than reasoned about.
// It outgrew the fixed 3072 B static buffer this route used to serialize into
// (3,448 B here), and an overflow is a 500, which a builder meets as a
// Configuration, Setup and Backup that will not load (#371). The route now
// allocates per request under a 6,144 B sanity ceiling (sendConfigSnapshot()),
// so this holds it to answering at all, with every field at its widest - wider
// than the firmware accepts, so the bound is a storage bound, not a hope:
//   - every string at its stored limit: the network names and passwords, the
//     dome peer, a Droid Build id in each half, the longest token for every
//     enumerated field (wifi mode, receiver mode, speed preset, run state);
//   - every number at its widest spelling for its type, and every flag the
//     payload carries as "false" (one byte longer than "true") where the state
//     can be false - including summaryDone, whose false is the longer word;
//   - every Servo Output row addressed and answered with the longest type;
//   - every Part fitted - the one field that grows whenever the catalog does;
//   - the guided run's visited record at its declared maximum;
//   - every Component Toggle on at boot, the longest the booted list can be,
//     and the longest radio and sound member ids.
void test_the_worst_case_config_still_fits_the_response_buffer() {
    Preferences prefs;
    prefs.begin("proto", false);
    prefs.clear();
    ServoOutputRepairReport repair = {};
    configLoadServoOutputs(prefs, &repair);
    prefs.end();
    for (size_t i = 0; i < SERVO_LEGACY_FIELD_SET_COUNT; ++i) {
        ServoOutputEdit edit = {};
        edit.driver = SERVO_DRIVER_LEDC;
        edit.channel = SERVO_LEGACY_FIELD_SETS[i].channel;
        edit.fields = SERVO_FIELD_OPEN | SERVO_FIELD_CLOSE | SERVO_FIELD_COMPONENT;
        edit.open_us = 2500;
        edit.close_us = 2500;
        edit.component = SERVO_COMP_MG996R;
        configCacheApplyServoOutputEdits(&edit, 1);
    }

    ConfigSnapshot snap = {};
    snap.wifi.mode = WifiMode::STANDALONE_AP;
    memset(snap.wifi.sta_ssid, 'S', sizeof(snap.wifi.sta_ssid) - 1);
    memset(snap.wifi.ap_ssid, 'A', sizeof(snap.wifi.ap_ssid) - 1);
    memset(snap.wifi.sta_password, 'P', sizeof(snap.wifi.sta_password) - 1);
    memset(snap.wifi.ap_password, 'Q', sizeof(snap.wifi.ap_password) - 1);
    memset(snap.dome.dome_wifi_peer_ip, '9', sizeof(snap.dome.dome_wifi_peer_ip) - 1);
    snap.drive.speedLimitMax = INT16_MIN;
    snap.drive.speedPresetSlow = INT16_MIN;
    snap.drive.speedPresetNormal = INT16_MIN;
    snap.drive.speedPresetTurbo = INT16_MIN;
    snap.drive.speedPresetActive = SpeedPresetId::Normal;
    snap.drive.sbusTimeoutMs = UINT32_MAX;
    snap.drive.webDriveTimeoutMs = UINT32_MAX;
    snap.dome.dome_neutral_us = UINT16_MAX;
    snap.dome.dome_min_pulse_us = UINT16_MAX;
    snap.dome.dome_max_pulse_us = UINT16_MAX;
    snap.dome.dome_speed_limit_pct = UINT8_MAX;
    snap.dome.dome_rnd_speed_pct = UINT8_MAX;
    snap.dome.dome_rnd_pause_min = UINT8_MAX;
    snap.dome.dome_rnd_pause_max = UINT8_MAX;
    snap.dome.dome_rnd_move_ms = UINT16_MAX;
    snap.system.logLevel = UINT8_MAX;
    snap.system.rc_input_mode = RC_INPUT_STANDARD_PWM;
    snap.system.rc_member = 6;      // rc_transmitter_elrs, the longest radio id
    snap.system.sound_member = 21;  // dfplayer_mini, the longest sound id
    configCacheReplace(snap);
    configCacheSetActiveWifi(snap.wifi);
    configCacheSetActiveSoundMember(21);
    configCacheSetActiveRcInput(rcInputActiveConfigFromSystem(snap.system));
    SystemConfig allOn = snap.system;
    for (size_t i = 0; i < kComponentToggleFieldCount; ++i) {
        allOn.*(kComponentToggleFields[i].field) = true;
    }
    configCacheSetActiveComponentToggles(allOn);

    DroidBuildConfig build = {};
    droidBuildDefaults(&build);
    TEST_ASSERT_TRUE(droidDesignChoiceSet(&build.dome, "dddddddddddd", "vvvvvvvvvvvv"));
    TEST_ASSERT_TRUE(droidDesignChoiceSet(&build.body, "bbbbbbbbbbbb", "wwwwwwwwwwww"));
    for (size_t i = 0; i < DROID_PART_COUNT; ++i) {
        TEST_ASSERT_TRUE(droidFittedPartsFit(&build.fitted, droidPartIdAt(i)));
    }
    configRecordDroidBuildMerge(build, ~0u);

    GuidedSetupConfig guided = {};
    guidedSetupDefaults(&guided);
    std::string visited;
    for (size_t i = 0; i < GUIDED_SETUP_STEP_MAX; ++i) {
        char key[GUIDED_SETUP_STEP_KEY_MAX + 1] = {};
        snprintf(key, sizeof(key), "step%08u", (unsigned)i);
        if (!visited.empty()) visited += ",";
        visited += key;
    }
    TEST_ASSERT_EQUAL_UINT32(0, (uint32_t)guidedSetupVisitedSet(&guided, visited.c_str()));
    guided.recorded = true;
    guided.run = GUIDED_SETUP_COMPLETED;
    guided.summaryDone = false;
    configRecordGuidedSetupMerge(guided, ~0u);

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleConfigGet(req);

    // A 500 here is the overflow branch, which is what this test exists to
    // catch before a builder meets it as a blank config page. The payload was
    // past the old 3072 B static buffer until #423 took the Outputs off it
    // (ADR 0068): 2530 B measured, the worst case a restore posts back.
    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
    TEST_ASSERT_GREATER_THAN_UINT32(2048u, (uint32_t)strlen(backend.sentBody));
    TEST_ASSERT_LESS_THAN_UINT32(6144u, (uint32_t)strlen(backend.sentBody));
    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, backend.sentBody));
    TEST_ASSERT_EQUAL_UINT32((uint32_t)DROID_PART_COUNT,
                             (uint32_t)doc["droidBuild"]["fitted"].as<JsonArray>().size());
    TEST_ASSERT_EQUAL_UINT32((uint32_t)GUIDED_SETUP_STEP_MAX,
                             (uint32_t)doc["guidedSetup"]["visited"].as<JsonArray>().size());
    // Every toggle but an Output's: an Output's tick is on its row.
    TEST_ASSERT_EQUAL_UINT32((uint32_t)(kComponentToggleFieldCount - BOARD_OUTPUT_COUNT),
                             (uint32_t)doc["activeToggles"].as<JsonArray>().size());
}

// --- GET /api/servo/outputs (ADR 0050, #347) --------------------------------

namespace {

void seedUnwiredServoOutputRows() {
    Preferences prefs;
    prefs.begin("proto", false);
    prefs.clear();
    ServoOutputRepairReport report = {};
    configLoadServoOutputs(prefs, &report);
    prefs.end();
}

void moveOnto(const char* part, uint8_t channel) {
    ServoOutputPartMove move = {};
    snprintf(move.part, sizeof(move.part), "%s", part);
    move.fromOutput = false;
    move.toOutput = true;
    move.toDriver = SERVO_DRIVER_LEDC;
    move.toChannel = channel;
    TEST_ASSERT_EQUAL_UINT8(SERVO_PART_MOVED, configCacheMoveServoOutputPart(move));
}

}  // namespace

// Every live row, addressed the way a move names it, with every Part it drives -
// a ganged wire lists both, and an Output driving nothing says so with an empty
// list rather than by being left out.
void test_the_servo_outputs_answer_lists_every_row_and_all_its_parts() {
    seedUnwiredServoOutputRows();
    moveOnto("utilUp", LEDC_CH_ARM1);
    moveOnto("doorFL", LEDC_CH_ARM1);

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleServoOutputsGet(req);

    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, backend.sentBody));
    JsonArray outputs = doc["outputs"].as<JsonArray>();
    TEST_ASSERT_EQUAL_UINT32((uint32_t)SERVO_OUTPUT_ROW_DEFAULT_COUNT, (uint32_t)outputs.size());

    TEST_ASSERT_EQUAL_STRING("ledc:0", outputs[0]["address"] | "");
    TEST_ASSERT_EQUAL_STRING("ARM1", outputs[0]["name"] | "");
    TEST_ASSERT_EQUAL_UINT32(2u, (uint32_t)outputs[0]["parts"].as<JsonArray>().size());
    TEST_ASSERT_EQUAL_STRING("utilUp", outputs[0]["parts"][0] | "");
    TEST_ASSERT_EQUAL_STRING("doorFL", outputs[0]["parts"][1] | "");

    TEST_ASSERT_EQUAL_STRING("ledc:3", outputs[2]["address"] | "");
    TEST_ASSERT_EQUAL_STRING("ARM3", outputs[2]["name"] | "");
    TEST_ASSERT_TRUE(outputs[2]["parts"].is<JsonArray>());
    TEST_ASSERT_EQUAL_UINT32(0u, (uint32_t)outputs[2]["parts"].as<JsonArray>().size());
}

// Where each Output has been told to be, against the band both marks are drawn
// across (#362). Both widths are commanded - ServoTask's mirror, read through
// captureServoOutputCommanded() - and an Output with no pulse on it answers null
// for both, rather than a zero that reads as a position.
//
// AUX1 is armId 2 on LEDC channel 3, so a read that used the channel as the
// mirror index would hand AUX1 AUX2's position; the widths below differ on every
// Output so that mistake cannot pass.
void test_the_servo_outputs_answer_carries_each_commanded_position_and_its_band() {
    seedUnwiredServoOutputRows();
    ServoOutputEdit micro = {};
    micro.driver = SERVO_DRIVER_LEDC;
    micro.channel = LEDC_CH_AUX2;
    micro.fields = SERVO_FIELD_COMPONENT;
    micro.component = SERVO_COMP_MG90S;
    configCacheApplyServoOutputEdits(&micro, 1);

    // The droid started with ARM1 and ARM2 wired and driven, the rest not.
    g_test_servo_wired_at_start_mask = 0x03;
    g_test_servo_driven_mask = 0x03;

    robotState.servoCommanded[0] = {1600, 1900, true, 0};   // ARM1, part way through a move
    robotState.servoCommanded[1] = {1500, 1500, true, 2};   // ARM2, standing, nudged twice
    robotState.servoCommanded[2] = {1100, 1200, false, 1};  // AUX1, no pulse whatever the widths, one nudge refused
    robotState.servoCommanded[3] = {2400, 2400, true, 0};   // AUX2, an MG90S near its top
    robotState.servoCommanded[4] = {0, 0, false, 0};        // AUX3, never driven

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleServoOutputsGet(req);
    robotState = RobotState{};

    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, backend.sentBody));
    JsonArray outputs = doc["outputs"].as<JsonArray>();

    TEST_ASSERT_EQUAL_STRING("ledc:0", outputs[0]["address"] | "");
    TEST_ASSERT_EQUAL_UINT16(1000, outputs[0]["bandLoUs"] | 0);
    TEST_ASSERT_EQUAL_UINT16(2000, outputs[0]["bandHiUs"] | 0);
    TEST_ASSERT_EQUAL_UINT16(1600, outputs[0]["commandedUs"] | 0);
    TEST_ASSERT_EQUAL_UINT16(1900, outputs[0]["targetUs"] | 0);

    TEST_ASSERT_EQUAL_UINT16(1500, outputs[1]["commandedUs"] | 0);
    TEST_ASSERT_EQUAL_UINT16(1500, outputs[1]["targetUs"] | 0);
    // The Find by Moving count rides the same answer (#363): a run reads it
    // before it asks and knows the nudge is over when it has gone up.
    TEST_ASSERT_EQUAL_UINT8(2, outputs[1]["nudgesDone"] | 99);
    TEST_ASSERT_EQUAL_UINT8(0, outputs[0]["nudgesDone"] | 99);

    TEST_ASSERT_EQUAL_STRING("ledc:4", outputs[3]["address"] | "");
    TEST_ASSERT_EQUAL_UINT16(500, outputs[3]["bandLoUs"] | 0);
    TEST_ASSERT_EQUAL_UINT16(2500, outputs[3]["bandHiUs"] | 0);
    TEST_ASSERT_EQUAL_UINT16(2400, outputs[3]["commandedUs"] | 0);

    // Not pulsing is said with null on the wire - both keys present, neither a
    // number - so an absent key and a stalled table cannot look the same. The
    // nudge count is a number whatever the pulse: a refused nudge on an Output
    // with no pulse still ended, and a run waiting on it must see that. And
    // `limp` says WHY there is no pulse (#364): AUX1 and AUX3 have never been
    // driven, which is not the same answer as a dial having let go of them.
    TEST_ASSERT_NOT_NULL(strstr(
        backend.sentBody,
        "{\"address\":\"ledc:3\",\"name\":\"ARM3\",\"id\":\"aux1\",\"switchable\":true,"
        "\"lightCapable\":true,\"wired\":false,\"component\":\"none\",\"ledCount\":1,"
        "\"throwMs\":1000,\"accelMs\":250,\"ease\":\"none\",\"release\":0,\"boot\":\"limp\",\"openUs\":2000,"
        "\"centreUs\":1500,\"closeUs\":1000,\"calibrated\":false,\"parts\":[],"
        "\"bandLoUs\":1000,\"bandHiUs\":2000,\"narrowedFrom\":null,\"commandedUs\":null,"
        "\"targetUs\":null,"
        "\"held\":false,\"limp\":\"off\",\"nudgesDone\":1,"
        "\"activeWired\":false,\"driven\":false}"));
    TEST_ASSERT_NOT_NULL(strstr(
        backend.sentBody,
        "{\"address\":\"ledc:5\",\"name\":\"ARM5\",\"id\":\"aux3\",\"switchable\":true,"
        "\"lightCapable\":true,\"wired\":false,\"component\":\"none\",\"ledCount\":1,"
        "\"throwMs\":1000,\"accelMs\":250,\"ease\":\"none\",\"release\":0,\"boot\":\"limp\",\"openUs\":2000,"
        "\"centreUs\":1500,\"closeUs\":1000,\"calibrated\":false,\"parts\":[],"
        "\"bandLoUs\":1000,\"bandHiUs\":2000,\"narrowedFrom\":null,\"commandedUs\":null,"
        "\"targetUs\":null,"
        "\"held\":false,\"limp\":\"off\",\"nudgesDone\":0,"
        "\"activeWired\":false,\"driven\":false}"));
}

// A wired tick saved after boot is read at the next start (ADR 0027), so the
// row says both: the tick as saved, and what the droid started with and drives
// (#364, reopened from the #355 bench, where ARM1 ticked live read `wired: true`
// and no page could tell that nothing drove it until a restart).
void test_the_servo_outputs_answer_says_a_tick_saved_since_boot_waits_for_a_restart() {
    seedUnwiredServoOutputRows();
    ConfigSnapshot snap = {};
    configCacheRead(&snap);
    snap.system.enable_arm1 = true;
    configCacheReplace(snap);
    g_test_servo_wired_at_start_mask = 0x00;
    g_test_servo_driven_mask = 0x00;

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleServoOutputsGet(req);

    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, backend.sentBody));
    JsonObject arm1 = doc["outputs"][0];
    TEST_ASSERT_EQUAL_STRING("ledc:0", arm1["address"] | "");
    TEST_ASSERT_TRUE(arm1["wired"] | false);
    TEST_ASSERT_FALSE(arm1["activeWired"] | true);
    TEST_ASSERT_FALSE(arm1["driven"] | true);
}

// What was on a wire is read at start too (ADR 0027): a strip put on ARM4 and
// its LED count saved since both wait for a restart, and the row says what the
// droid started with beside them, from AuxLedTask's own start (#364). An Output
// that can carry no light has no count to report.
void test_the_servo_outputs_answer_says_what_each_wire_carried_at_start() {
    seedUnwiredServoOutputRows();
    ServoOutputEdit strip = {};
    strip.driver = SERVO_DRIVER_LEDC;
    strip.channel = LEDC_CH_AUX2;
    strip.fields = (uint16_t)(SERVO_FIELD_COMPONENT | SERVO_FIELD_LED_COUNT);
    strip.component = SERVO_COMP_RGB;
    strip.led_count = 12;
    configCacheApplyServoOutputEdits(&strip, 1);

    g_test_aux_led_at_start_set = true;
    for (size_t i = 0; i < BOARD_OUTPUT_COUNT; ++i) {
        g_test_aux_led_component_at_start[i] = SERVO_COMP_MG996R;
        g_test_aux_led_count_at_start[i] = 1;
    }
    g_test_aux_led_component_at_start[4] = SERVO_COMP_RGB;  // ARM5 started lit, 8 LEDs
    g_test_aux_led_count_at_start[4] = 8;

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleServoOutputsGet(req);

    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, backend.sentBody));
    JsonObject arm4 = doc["outputs"][3];
    TEST_ASSERT_EQUAL_STRING("ledc:4", arm4["address"] | "");
    TEST_ASSERT_EQUAL_STRING("rgb", arm4["component"] | "");
    TEST_ASSERT_EQUAL_UINT8(12, arm4["ledCount"] | 0);
    // Present and null - a servo was on the wire - which a missing key is not.
    bool reported = false;
    for (JsonPair field : arm4) {
        reported = reported || strcmp(field.key().c_str(), "activeLight") == 0;
    }
    TEST_ASSERT_TRUE(reported);
    TEST_ASSERT_TRUE(arm4["activeLight"].isNull());
    TEST_ASSERT_EQUAL_UINT8(1, arm4["activeLedCount"] | 0);

    JsonObject arm5 = doc["outputs"][4];
    TEST_ASSERT_EQUAL_STRING("rgb", arm5["activeLight"] | "");
    TEST_ASSERT_EQUAL_UINT8(8, arm5["activeLedCount"] | 0);

    JsonObject arm1 = doc["outputs"][0];
    TEST_ASSERT_TRUE(arm1["activeLight"].isNull());
    TEST_ASSERT_FALSE(arm1["activeLedCount"].is<uint8_t>());
}

// What the calibration dial reads off this answer (#364, ADR 0064): the band it
// opens at and the component that set it, the three widths it captures into,
// whether anybody has measured them, whether a dial holds the Output, and why
// there is no pulse when there is none.
//
// The reversed pair is the part that has to survive the wire: `openUs` is
// whichever end the builder recorded as open, and a surface that sorted the two
// would be the invert flag ADR 0041 refuses arriving by the back door.
void test_the_servo_outputs_answer_carries_what_the_dial_edits() {
    seedUnwiredServoOutputRows();

    // ARM1 calibrated with a reversed linkage: open is the LOWER number.
    ServoOutputEdit reversed = {};
    reversed.driver = SERVO_DRIVER_LEDC;
    reversed.channel = LEDC_CH_ARM1;
    reversed.fields = (uint16_t)(SERVO_FIELD_OPEN | SERVO_FIELD_CLOSE);
    reversed.open_us = 1150;
    reversed.close_us = 1850;
    configCacheApplyServoOutputEdits(&reversed, 1);
    // An MG90S on AUX2, which is the row the dial may open at the full band.
    ServoOutputEdit micro = {};
    micro.driver = SERVO_DRIVER_LEDC;
    micro.channel = LEDC_CH_AUX2;
    micro.fields = SERVO_FIELD_COMPONENT;
    micro.component = SERVO_COMP_MG90S;
    configCacheApplyServoOutputEdits(&micro, 1);

    robotState.servoCommanded[0] = {1600, 1600, true, 0, true, SERVO_LIMP_OFF};   // ARM1, a dial has it
    robotState.servoCommanded[1] = {0, 0, false, 0, false, SERVO_LIMP_CEILING};   // ARM2, the ten minutes ran out
    robotState.servoCommanded[2] = {0, 0, false, 0, false, SERVO_LIMP_RELEASED};  // AUX1, pulses off
    robotState.servoCommanded[3] = {2400, 2400, true, 0, false, SERVO_LIMP_OFF};  // AUX2, driven, no dial
    robotState.servoCommanded[4] = {0, 0, false, 0, false, SERVO_LIMP_ESTOP};     // AUX3, the estop let go

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleServoOutputsGet(req);
    robotState = RobotState{};

    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, backend.sentBody));
    JsonArray outputs = doc["outputs"].as<JsonArray>();

    // The pair keeps its direction: open below close, exactly as recorded.
    TEST_ASSERT_EQUAL_UINT16(1150, outputs[0]["openUs"] | 0);
    TEST_ASSERT_EQUAL_UINT16(1850, outputs[0]["closeUs"] | 0);
    // Centre followed the two ends, because the row is still unmeasured.
    TEST_ASSERT_EQUAL_UINT16(1500, outputs[0]["centreUs"] | 0);
    // And it IS still unmeasured, which is the distinction this ticket turns
    // on: typing two numbers into a form is an edit, and only a capture -- the
    // builder driving the part until it looks right and pressing the button --
    // says a human measured this Output against its linkage
    // (servoOutputCapture() sets the bit, servoOutputApplyEdit() does not).
    TEST_ASSERT_FALSE(outputs[0]["calibrated"] | true);
    TEST_ASSERT_EQUAL_STRING("mg996r", outputs[0]["component"] | "");
    TEST_ASSERT_TRUE(outputs[0]["held"] | false);

    // A row nobody has touched at all says the same thing, with the band's own
    // ends rather than anybody's calibration.
    TEST_ASSERT_FALSE(outputs[2]["calibrated"] | true);
    TEST_ASSERT_EQUAL_STRING("none", outputs[2]["component"] | "");
    TEST_ASSERT_EQUAL_UINT16(2000, outputs[2]["openUs"] | 0);
    TEST_ASSERT_EQUAL_UINT16(1000, outputs[2]["closeUs"] | 0);

    // The wide band is the component's, and it reaches the answer as the word
    // a builder chose as well as the two numbers it decides.
    TEST_ASSERT_EQUAL_STRING("mg90s", outputs[3]["component"] | "");
    TEST_ASSERT_EQUAL_UINT16(500, outputs[3]["bandLoUs"] | 0);
    TEST_ASSERT_EQUAL_UINT16(2500, outputs[3]["bandHiUs"] | 0);
    TEST_ASSERT_FALSE(outputs[3]["held"] | true);

    // Every way an Output can be limp reads differently, which is the whole
    // point: "ten minutes is the most a dial holds" is not "you pressed pulses
    // off" and neither is "the estop let go".
    TEST_ASSERT_EQUAL_STRING("ceiling", outputs[1]["limp"] | "");
    TEST_ASSERT_EQUAL_STRING("pulses-off", outputs[2]["limp"] | "");
    TEST_ASSERT_EQUAL_STRING("estop", outputs[4]["limp"] | "");
    TEST_ASSERT_EQUAL_STRING("off", outputs[3]["limp"] | "");
}

// The largest answer the table can give: every row it can hold, each at the
// longest address, holding as many of the Parts the catalog declares as its
// slots take - every one of them, where the table has the slots for the whole
// catalog. The route refuses a payload at its ceiling with a 500, so the bound
// is measured here rather than argued about - the catalog grows, and this is
// where that growth would first show.
void test_a_full_table_of_outputs_fits_under_the_route_ceiling() {
    ServoOutputTable table = {};
    servoOutputTableDefaults(&table);
    table.count = SERVO_OUTPUT_ROW_MAX;
    const size_t slots = (size_t)SERVO_OUTPUT_ROW_MAX * SERVO_OUTPUT_PART_SLOTS;
    const size_t placed = DROID_PART_COUNT < slots ? DROID_PART_COUNT : slots;
    for (size_t i = 0; i < placed; ++i) {
        TEST_ASSERT_TRUE(servoOutputAddPart(&table.rows[i / SERVO_OUTPUT_PART_SLOTS],
                                            droidPartIdAt(i)));
    }

    Preferences prefs;
    prefs.begin("proto", false);
    prefs.clear();
    PrefsWriter writer(prefs);
    TEST_ASSERT_TRUE(writeServoOutputTableForTest(table, writer));
    ServoOutputRepairReport report = {};
    configLoadServoOutputs(prefs, &report);
    prefs.end();
    TEST_ASSERT_EQUAL_UINT8(SERVO_OUTPUT_ROW_MAX, configCacheServoOutputCount());

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleServoOutputsGet(req);

    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
    // 3229 B measured at #362, when every row gained its band and commanded
    // position; 3589 B at #363, when every row gained its nudge count; and
    // 6209 B at #364, when every row gained the seven fields the calibration
    // dial reads -- the fitted component, the three recorded widths, the
    // `calibrated` bit, whether a dial holds the Output and why it has no
    // pulse. 109 B a row, and the route refuses at 8192. 6800 B at #417, when
    // every row gained `narrowedFrom` - null here, 20 B a row; only the five
    // rows `main`'s fixed key sets addressed can carry a pair instead, 24 B
    // more each, so the ceiling of that is 6920 B. 9536 B at #423, when the
    // row became the one place an Output is read - its wired tick, what it can
    // save, its LED count, its Motion Profile and boot behaviour - and the
    // route refuses at 12288. #364 then gave every row what the droid started
    // with, `activeWired` and `driven`, 33-35 B a row: 2281 B for this table
    // on artoo-esp32, and about 10.4 KB on the twenty-four (estimated from the
    // per-row cost, not measured - that case is not built here). #443 gave
    // every row its release time, 12-16 B: about 10.8 KB there at the most,
    // estimated the same way.
    //
    // Twenty-four rows is the most the table holds on every chip again since
    // the PCA9685 landed (#444; #428 had held artoo-esp32, the chip this suite
    // builds, to five), so this is the full case once more. The five board
    // Outputs alone answer in 1948 B, which is what the Parts page's
    // one-second bench feed carries without an expander.
    TEST_ASSERT_LESS_THAN_UINT32(12288u, (uint32_t)strlen(backend.sentBody));
    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, backend.sentBody));
    JsonArray outputs = doc["outputs"].as<JsonArray>();
    TEST_ASSERT_EQUAL_UINT32((uint32_t)SERVO_OUTPUT_ROW_MAX, (uint32_t)outputs.size());
    size_t parts = 0;
    for (JsonObject output : outputs) {
        parts += output["parts"].as<JsonArray>().size();
    }
    TEST_ASSERT_EQUAL_UINT32((uint32_t)placed, (uint32_t)parts);

    // Leave a controller nobody has wired for whatever runs next.
    seedUnwiredServoOutputRows();
}

// The Part a board suggests for an Output rides that Output's row, where
// Wiring reads it for the picker's *suggested* mark (#411), and it names a Part
// the catalog models: a suggestion no Part answers to marks nothing, and the
// page would carry a dead word it cannot check. Every other row is silent.
void test_each_output_row_carries_the_part_its_board_suggests_and_no_other() {
    seedUnwiredServoOutputRows();
    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleServoOutputsGet(req);
    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
    JsonDocument rows;
    TEST_ASSERT_FALSE(deserializeJson(rows, backend.sentBody));

    size_t suggested = 0;
    for (const BoardOutput& output : BOARD_OUTPUTS) {
        char address[SERVO_OUTPUT_ADDRESS_STR_MAX + 1] = {};
        servoOutputFormatAddress(address, sizeof(address), SERVO_DRIVER_LEDC, output.channel);
        JsonObject row;
        for (JsonObject each : rows["outputs"].as<JsonArray>()) {
            if (strcmp(each["address"] | "", address) == 0) row = each;
        }
        TEST_ASSERT_FALSE_MESSAGE(row.isNull(), address);
        if (output.suggestedPart == nullptr) {
            TEST_ASSERT_FALSE_MESSAGE(row["suggestedPart"].is<const char*>(), address);
            continue;
        }
        TEST_ASSERT_TRUE_MESSAGE(droidPartIdIsKnown(output.suggestedPart), output.suggestedPart);
        TEST_ASSERT_EQUAL_STRING(output.suggestedPart, row["suggestedPart"] | "");
        ++suggested;
    }
    // The two utility arms, on both boards (docs/pin_map.md).
    TEST_ASSERT_EQUAL_UINT(2u, suggested);
}

// A SyRen 10 stored sharing the Sabertooth's wire in a pair the boot will not
// run starts on the dome pin (domeRotationBindMember(), #612). GET reports why
// the boot did that, beside activeProtocol, and the same rule over the SAVED
// Settings (#614): the page tells "still the pair the droid cannot run" from
// "fixed, a restart owed" with these two and holds no copy of the rule.
namespace {

struct DomeFallbackGet {
    std::string active;  // components.domeRotation.activeFallback, "" when absent
    std::string saved;   // components.domeRotation.fallback, "" when absent
    std::string activeProtocol;
};

// Boot with `booted`, then save `saved`, then GET.
DomeFallbackGet bootSaveAndGet(const SystemConfig& booted, const SystemConfig& saved) {
    driveBindFootDriveMember(booted.foot_drive_member, (uint8_t)FootDriveProtocol::RcPwm);
    domeRotationBindMember(booted.dome_rotation_member, booted.dome_rotation_protocol,
                           booted.sabertooth_baud);
    ConfigSnapshot snap = readSnapshot();
    snap.system = saved;
    configCacheReplace(snap);

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleConfigGet(req);
    JsonDocument doc;
    TEST_ASSERT_FALSE(deserializeJson(doc, backend.sentBody));
    JsonVariant dome = doc["components"]["domeRotation"];
    return {dome["activeFallback"] | "", dome["fallback"] | "", dome["activeProtocol"] | ""};
}

}  // namespace

void test_the_syren_boot_fallback_and_the_saved_verdict_are_reported() {
    const ComponentPartEntry* syren = componentPartById(kSyren10RegistryId);
    const ComponentPartEntry* esc70 = componentPartById(kIsdtEsc70RegistryId);
    const ComponentPartEntry* sabertooth = componentPartById(kSabertoothRegistryId);
    const ComponentPartEntry* hoverboard = componentPartById(kHoverboardRegistryId);
    TEST_ASSERT_NOT_NULL(syren);
    TEST_ASSERT_NOT_NULL(esc70);
    TEST_ASSERT_NOT_NULL(sabertooth);
    TEST_ASSERT_NOT_NULL(hoverboard);
    const uint8_t shared = (uint8_t)DomeRotationProtocol::DePacketSerial;
    const uint8_t pin = (uint8_t)DomeRotationProtocol::RcPwm;
    const uint8_t at38400 = 2;
    const uint8_t at115200 = 3;
    TEST_ASSERT_EQUAL_UINT32(38400, kSabertoothBauds[at38400]);
    TEST_ASSERT_EQUAL_UINT32(115200, kSabertoothBauds[at115200]);

    SystemConfig tooFast = readSnapshot().system;
    tooFast.foot_drive_member = sabertooth->value;
    tooFast.dome_rotation_member = syren->value;
    tooFast.dome_rotation_protocol = shared;
    tooFast.sabertooth_baud = at115200;

    // Booted at 115200 and still saved so: both say why.
    DomeFallbackGet got = bootSaveAndGet(tooFast, tooFast);
    TEST_ASSERT_EQUAL_STRING("rc_pwm", got.activeProtocol.c_str());
    TEST_ASSERT_EQUAL_STRING("baud_too_fast", got.active.c_str());
    TEST_ASSERT_EQUAL_STRING("baud_too_fast", got.saved.c_str());

    // 38400 saved since: the boot's reason stays, the saved pair works.
    SystemConfig fixedBaud = tooFast;
    fixedBaud.sabertooth_baud = at38400;
    got = bootSaveAndGet(tooFast, fixedBaud);
    TEST_ASSERT_EQUAL_STRING("baud_too_fast", got.active.c_str());
    TEST_ASSERT_EQUAL_STRING("", got.saved.c_str());

    // No Sabertooth: the hoverboard as the Foot Drive.
    SystemConfig noSabertooth = tooFast;
    noSabertooth.foot_drive_member = hoverboard->value;
    noSabertooth.sabertooth_baud = at38400;
    got = bootSaveAndGet(noSabertooth, noSabertooth);
    TEST_ASSERT_EQUAL_STRING("rc_pwm", got.activeProtocol.c_str());
    TEST_ASSERT_EQUAL_STRING("no_sabertooth", got.active.c_str());
    TEST_ASSERT_EQUAL_STRING("no_sabertooth", got.saved.c_str());

    // The Sabertooth saved since: the saved pair works.
    got = bootSaveAndGet(noSabertooth, fixedBaud);
    TEST_ASSERT_EQUAL_STRING("no_sabertooth", got.active.c_str());
    TEST_ASSERT_EQUAL_STRING("", got.saved.c_str());

    // A pair that runs, the SyRen on the dome pin, and the ISDT ESC70: neither.
    for (const SystemConfig& runs : {fixedBaud, [&] {
             SystemConfig c = tooFast;
             c.dome_rotation_protocol = pin;
             return c;
         }(), [&] {
             SystemConfig c = tooFast;
             c.dome_rotation_member = esc70->value;
             return c;
         }()}) {
        got = bootSaveAndGet(runs, runs);
        TEST_ASSERT_EQUAL_STRING("", got.active.c_str());
        TEST_ASSERT_EQUAL_STRING("", got.saved.c_str());
    }

    // Leave the suite's other GETs the default binding.
    driveBindFootDriveMember(COMPONENT_MEMBER_NONE, (uint8_t)FootDriveProtocol::RcPwm);
    domeRotationBindMember(COMPONENT_MEMBER_NONE, shared, kSabertoothBaudDefault);
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_the_servo_outputs_answer_lists_every_row_and_all_its_parts);
    RUN_TEST(test_the_servo_outputs_answer_carries_each_commanded_position_and_its_band);
    RUN_TEST(test_the_servo_outputs_answer_carries_what_the_dial_edits);
    RUN_TEST(test_the_servo_outputs_answer_says_a_tick_saved_since_boot_waits_for_a_restart);
    RUN_TEST(test_the_servo_outputs_answer_says_what_each_wire_carried_at_start);
    RUN_TEST(test_a_full_table_of_outputs_fits_under_the_route_ceiling);
    RUN_TEST(test_get_returns_config_json);
    RUN_TEST(test_the_booted_toggles_and_receiver_differ_from_a_staged_save);
    RUN_TEST(test_the_syren_boot_fallback_and_the_saved_verdict_are_reported);
    RUN_TEST(test_pending_apply_is_false_when_staged_matches_active);
    RUN_TEST(test_every_output_is_read_whole_from_its_row_and_not_from_the_config);
    RUN_TEST(test_each_output_row_carries_the_part_its_board_suggests_and_no_other);
    RUN_TEST(test_pending_apply_is_true_when_staged_differs_from_active);
    RUN_TEST(test_worst_case_config_fits_the_response_buffer);
    RUN_TEST(test_the_droid_build_reaches_the_config_payload);
    RUN_TEST(test_the_worst_case_config_still_fits_the_response_buffer);
    return UNITY_END();
}
