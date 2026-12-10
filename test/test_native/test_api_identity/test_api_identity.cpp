// =============================================================================
// test/test_native/test_api_identity/test_api_identity.cpp
//
// Native unit tests for the /api/identity handlers through the WebRequest
// seam's host-test backend (ADR 0021). Drives handleIdentityGet() /
// handleIdentityPost() exactly as a device backend would, asserting on the
// captured response -- no vendor web-server types anywhere.
// =============================================================================
#include <unity.h>

#include <cstdio>
#include <cstring>

#include "api_identity.h"
#include "board_lane_wire.h"
#include "component_registry.h"
#include "config.h"
#include "config_cache.h"
#include "drive_backend.h"      // kSabertoothRegistryId
#include "drive_foot_member.h"  // driveBindFootDriveMember() - what the boot reports as active
#include "dome_rotation_backend.h"  // kSyren10RegistryId
#include "dome_rotation_member.h"   // domeRotationBindMember() - the Dome Rotation boot binding
#include "seq_store_util.h"  // seqStoreCapacityCheck() - what refuses a file over the cap
#include "web_request_test_backend.h"
#include "config_write_window_check.h"  // the holder check this suite arms (#418)
#include "config_write_window_test_hooks.h"  // ConfigWriteWindowForTest - seeding stands in for a window

namespace {

// learned_sequence_cap is written out, not composed from SEQ_STORE_CAP: it is
// the board fact the Sequences page reads (ADR 0065, amended 2026-09-25), and
// the native env builds the artoo-esp32, which stores five. Its per-file byte
// cap is written out the same way: 12 KB on the artoo-esp32.
constexpr const char* kCapabilities =
    ",\"board\":\"artoo_esp32\",\"learned_sequence_cap\":5,"
    "\"learned_sequence_max_bytes\":12288,\"board_capabilities\":{"
    "\"PA_CAP_NATIVE_WIFI\":true,\"PA_CAP_HOSTED_WIFI\":false,"
    "\"PA_CAP_DRIVE_BACKEND_HOVERBOARD\":true,"
    "\"PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC\":false,"
    "\"PA_CAP_DRIVE_BACKEND_SABERTOOTH\":true,"
    "\"PA_CAP_FOOT_KILL_LINE\":false,"
    "\"PA_CAP_DEDICATED_AUDIO_UART\":false}";

constexpr const char* kBuildFlags =
    ",\"build_flags\":{\"PA_HEAP_PROFILE\":false,\"PA_HEAP_TRACING\":false,"
    "\"PA_ADMISSION_TRACE\":true}}";

// The Board Lane rows are composed from the pin-map constants rather than
// restated as literals here. A test that copies the GPIO numbers would be a
// second home for them, which is the defect the Lane exists to close -- and it
// would pass while the manifest reported a stale board's wiring.
void buildAvailabilitySuffix(char* out, size_t outSize) {
    snprintf(out, outSize,
             "%s,\"board_lanes\":{"
             "\"drive\":{\"uart\":%u,\"tx\":%u,\"rx\":%u},"
             "\"audio\":{\"uart\":%u,\"tx\":%u,\"rx\":%u},"
             "\"protor2link\":{\"uart\":%u,\"tx\":%u,\"rx\":%u,"
             "\"baud\":%lu,\"protocol\":\"%s\"}}%s",
             kCapabilities,
             (unsigned)UART_PORT_DRIVE, (unsigned)PIN_DRIVE_TX, (unsigned)PIN_DRIVE_RX,
             (unsigned)UART_PORT_AUDIO, (unsigned)PIN_AUDIO_TX, (unsigned)PIN_AUDIO_RX,
             (unsigned)UART_PORT_DOME, (unsigned)PIN_DOME_TX, (unsigned)PIN_DOME_RX,
             (unsigned long)kBoardLaneWire_protor2link.baud, kBoardLaneWire_protor2link.protocol,
             kBuildFlags);
}

void buildExpectedIdentity(char* out, size_t outSize, const char* droidName, bool mdnsUseName) {
    char suffix[IDENTITY_JSON_MAX_BYTES] = {};
    buildAvailabilitySuffix(suffix, sizeof(suffix));
    snprintf(out, outSize, "{\"droidName\":\"%s\",\"mdnsUseName\":%s%s", droidName,
             mdnsUseName ? "true" : "false", suffix);
}

void applyIdentity(const char* name, bool mdnsUseName) {
    ConfigSnapshot snap = {};
    configCacheRead(&snap);
    snprintf(snap.system.droid_name, sizeof(snap.system.droid_name), "%s", name);
    snap.system.mdns_use_name = mdnsUseName;
    {
        const ConfigWriteWindowForTest seed;
        configCacheReplace(snap);
    }
}

}  // namespace

void setUp() {
    applyIdentity("artoo", false);
    // Armed after this setUp()'s own seeding: from here every config write
    // must run inside a Write Window, as it must on the droid after boot (#418).
    configWriteWindowArm(true);
}

void tearDown() {
    const uint32_t misses = configWriteWindowMisses();
    configWriteWindowArm(false);
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, misses, "a config write ran outside its Write Window");
}

void test_get_returns_identity_json() {
    applyIdentity("r2-d2", true);
    WebRequestTestBackend backend;
    WebRequest req(&backend);

    handleIdentityGet(req);

    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
    TEST_ASSERT_EQUAL_STRING("application/json", backend.sentContentType);
    char expected[IDENTITY_JSON_MAX_BYTES] = {};
    buildExpectedIdentity(expected, sizeof(expected), "r2-d2", true);
    TEST_ASSERT_EQUAL_STRING(expected, backend.sentBody);
    TEST_ASSERT_EQUAL_UINT(1, backend.sendCalls);
}

void test_post_without_name_is_rejected() {
    WebRequestTestBackend backend;
    WebRequest req(&backend);

    handleIdentityPost(req);

    TEST_ASSERT_EQUAL_INT(400, backend.sentCode);
    TEST_ASSERT_EQUAL_STRING("{\"ok\":false,\"error\":\"droidName is required\"}", backend.sentBody);
}

void test_post_invalid_name_is_rejected() {
    const WebRequestTestParam params[] = {{"droidName", "R2 D2"}};
    WebRequestTestBackend backend;
    backend.params = params;
    backend.paramCount = 1;
    WebRequest req(&backend);

    handleIdentityPost(req);

    TEST_ASSERT_EQUAL_INT(400, backend.sentCode);
    TEST_ASSERT_NOT_NULL(strstr(backend.sentBody, "droidName must be 1..32"));
}

void test_post_overlong_name_is_rejected_not_truncated() {
    // 40 chars of otherwise-valid charset: must be rejected as over-long, not
    // silently truncated into a valid name by the seam's copy-out buffer.
    const char* longName = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    const WebRequestTestParam params[] = {{"droidName", longName}};
    WebRequestTestBackend backend;
    backend.params = params;
    backend.paramCount = 1;
    WebRequest req(&backend);

    handleIdentityPost(req);

    TEST_ASSERT_EQUAL_INT(400, backend.sentCode);
}

void test_post_valid_name_applies_and_echoes() {
    const WebRequestTestParam params[] = {{"droidName", "chopper"}, {"mdnsUseName", "true"}};
    WebRequestTestBackend backend;
    backend.params = params;
    backend.paramCount = 2;
    WebRequest req(&backend);

    handleIdentityPost(req);

    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
    char expected[IDENTITY_JSON_MAX_BYTES] = {};
    buildExpectedIdentity(expected, sizeof(expected), "chopper", true);
    TEST_ASSERT_EQUAL_STRING(expected, backend.sentBody);

    ConfigSnapshot snap = {};
    configCacheRead(&snap);
    TEST_ASSERT_EQUAL_STRING("chopper", snap.system.droid_name);
    TEST_ASSERT_TRUE(snap.system.mdns_use_name);
}

void test_identity_manifest_fits_fixed_budget_and_overflow_fails() {
    char body[IDENTITY_JSON_MAX_BYTES] = {};
    TEST_ASSERT_TRUE(formatIdentityJson(body, sizeof(body), "protor2", false));
    TEST_ASSERT_LESS_THAN(sizeof(body), strlen(body));
    TEST_ASSERT_NOT_NULL(strstr(body, "\"board_capabilities\""));
    TEST_ASSERT_NOT_NULL(strstr(body, "\"board_lanes\""));
    TEST_ASSERT_NOT_NULL(strstr(body, "\"build_flags\""));

    char tooSmall[64] = {};
    TEST_ASSERT_FALSE(formatIdentityJson(tooSmall, sizeof(tooSmall), "protor2", false));
}

// The handler's headroom arithmetic (src/web/api_identity.cpp) is stated for
// the worst case -- a DROID_NAME_MAX_LEN name -- but the case above uses a
// 10-character one, so it would keep passing with 22 bytes less headroom than
// the comment claims. Adding a fourth board capability (#254) spent 36 of the
// 85 bytes that arithmetic had; the three Board Lanes (#339) then spent 127 of
// what a 512 B budget carries, leaving 50, and the Learned Sequence cap
// (#426) spent 26 of those, leaving 24 on firebeetle2 (25 on the artoo-esp32,
// whose cap is one digit). protoR2link's baud and protocol (#369) cost 35,
// so the bound went to 576 B, leaving 53, and the per-file byte cap (#439)
// cost 35 more, leaving 18. The Flipsky Mini V6 MK5 drive gate (#543) cost 42, so the
// bound went to 640 B, leaving 40, and the Sabertooth drive gate (#571) cost
// all 40, leaving none on firebeetle2 (one on the artoo-esp32). The Foot Kill
// Line gate (#574) cost 30, so the bound went to 704 B, leaving 34. Assert the
// worst case directly: the next manifest row must not be able to overflow at
// 32 characters while a short name still fits.
void test_identity_manifest_fits_with_longest_droid_name() {
    char longName[DROID_NAME_MAX_LEN + 1];
    memset(longName, 'a', DROID_NAME_MAX_LEN);
    longName[DROID_NAME_MAX_LEN] = '\0';

    char body[IDENTITY_JSON_MAX_BYTES] = {};
    TEST_ASSERT_TRUE(formatIdentityJson(body, sizeof(body), longName, false));
    TEST_ASSERT_LESS_OR_EQUAL_UINT(sizeof(body) - 1, strlen(body));
    // Measured exactly, so the headroom src/web/api_identity.cpp hands the next
    // manifest row is the real one. This build reports four manifest values
    // true (NATIVE_WIFI, DRIVE_BACKEND_HOVERBOARD, DRIVE_BACKEND_SABERTOOTH,
    // ADMISSION_TRACE), each a byte shorter than false, so it is 4 B under that
    // comment's all-false worst case of 668 B for the artoo-esp32.
    TEST_ASSERT_EQUAL_UINT(664, strlen(body));
    TEST_ASSERT_NOT_NULL(strstr(body, "\"PA_CAP_DEDICATED_AUDIO_UART\":false"));
    // The last Board Lane row is the first thing an overflow would eat, and a
    // truncated payload must not reach the browser as a shorter valid one.
    TEST_ASSERT_NOT_NULL(strstr(body, "\"protor2link\":{"));
}

// The per-file cap the droid reports is the byte count its store refuses above,
// so the Rehearsal's size figure cannot tell a builder a sequence fits when the
// save would be refused, or the other way round (#439). Read back out of the
// payload rather than compared with SEQ_FILE_MAX_BYTES, because the number the
// browser sees is the one that has to agree with the refusal.
void test_identity_byte_cap_is_the_size_a_save_is_refused_above() {
    char body[IDENTITY_JSON_MAX_BYTES] = {};
    TEST_ASSERT_TRUE(formatIdentityJson(body, sizeof(body), "artoo", false));
    const char* key = strstr(body, "\"learned_sequence_max_bytes\":");
    TEST_ASSERT_NOT_NULL(key);
    unsigned reported = 0;
    TEST_ASSERT_EQUAL_INT(1, sscanf(key, "\"learned_sequence_max_bytes\":%u", &reported));

    const size_t plenty = 1024u * 1024u;
    TEST_ASSERT_TRUE(seqStoreCapacityCheck(false, 0, reported, plenty).ok);
    const ProtocolCheckResult over = seqStoreCapacityCheck(false, 0, reported + 1u, plenty);
    TEST_ASSERT_FALSE(over.ok);
    TEST_ASSERT_EQUAL_STRING("json", over.field);
}

// A Board Lane must report what the board's own pin-map arm declares. The
// manifest is an unguarded X-macro expanded twice in the serializer's
// translation unit, and the expensive failure there is a silently EMPTY object
// -- valid JSON, 200 OK, and no routing reaching the browser at all.
void test_identity_reports_the_drive_lane_from_the_pin_map() {
    char body[IDENTITY_JSON_MAX_BYTES] = {};
    TEST_ASSERT_TRUE(formatIdentityJson(body, sizeof(body), "artoo", false));
    TEST_ASSERT_NULL(strstr(body, "\"board_lanes\":{}"));

    char lane[64] = {};
    snprintf(lane, sizeof(lane), "\"drive\":{\"uart\":%u,\"tx\":%u,\"rx\":%u}",
             (unsigned)UART_PORT_DRIVE, (unsigned)PIN_DRIVE_TX, (unsigned)PIN_DRIVE_RX);
    TEST_ASSERT_NOT_NULL(strstr(body, lane));
}

// protoR2link's fixed facts reach the page from the firmware (#369): the lane
// carries the baud the dome link opens its UART with and the protocol it
// speaks, from the one row both read (include/board_lane_wire.h). A lane whose
// contract is its Component Member's must not carry one, or the page would
// state a second, possibly stale, answer for the drive or the sound module.
void test_identity_protor2link_lane_carries_its_wire_contract() {
    char body[IDENTITY_JSON_MAX_BYTES] = {};
    TEST_ASSERT_TRUE(formatIdentityJson(body, sizeof(body), "artoo", false));

    char lane[128] = {};
    snprintf(lane, sizeof(lane),
             "\"protor2link\":{\"uart\":%u,\"tx\":%u,\"rx\":%u,\"baud\":9600,\"protocol\":\"marcduino\"}",
             (unsigned)UART_PORT_DOME, (unsigned)PIN_DOME_TX, (unsigned)PIN_DOME_RX);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(body, lane), body);

    char drive[64] = {};
    snprintf(drive, sizeof(drive), "\"drive\":{\"uart\":%u,\"tx\":%u,\"rx\":%u}",
             (unsigned)UART_PORT_DRIVE, (unsigned)PIN_DRIVE_TX, (unsigned)PIN_DRIVE_RX);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(body, drive), body);
    char audio[64] = {};
    snprintf(audio, sizeof(audio), "\"audio\":{\"uart\":%u,\"tx\":%u,\"rx\":%u}",
             (unsigned)UART_PORT_AUDIO, (unsigned)PIN_AUDIO_TX, (unsigned)PIN_AUDIO_RX);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(body, audio), body);
}

// -----------------------------------------------------------------------------
// GET /api/identity/components -- the Component Registry lineup
// -----------------------------------------------------------------------------

// Every row reaches the browser, including the parts nothing drives. That is
// what makes a product we have not written a driver for visible as planned
// rather than silently absent (ADR 0042 amended 2026-09-09).
void test_components_payload_carries_every_row_with_its_name() {
    WebRequestTestBackend backend;
    WebRequest req(&backend);

    handleComponentsGet(req);

    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
    TEST_ASSERT_EQUAL_STRING("application/json", backend.sentContentType);
    TEST_ASSERT_TRUE(backend.sentChunked);

    for (size_t i = 0; i < COMPONENT_PART_COUNT; ++i) {
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(backend.sentBody, COMPONENT_PARTS[i].id),
                                     COMPONENT_PARTS[i].id);
        // The operator-visible name travels too: firmware and web assets are
        // uploaded separately, so a bare id would reach a builder as a bare id.
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(backend.sentBody, COMPONENT_PARTS[i].name),
                                     COMPONENT_PARTS[i].name);
    }
    for (size_t i = 0; i < COMPONENT_CATEGORY_TABLE_SIZE; ++i) {
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(backend.sentBody, COMPONENT_CATEGORIES[i].name),
                                     COMPONENT_CATEGORIES[i].name);
    }
}

// A roadmap row travels with no driver; a supported one this image carries
// travels with one. Both are asserted on the wire, because "included" is the
// field a picker decides selectability from.
void test_components_payload_separates_status_from_what_the_image_carries() {
    WebRequestTestBackend backend;
    WebRequest req(&backend);

    handleComponentsGet(req);

    TEST_ASSERT_NOT_NULL(strstr(backend.sentBody,
                                "\"id\":\"dfplayer_mini\",\"value\":21,\"name\":\"DFPlayer Mini\","
                                "\"category\":\"sound\",\"protocol\":\"dfplayer_serial\","
                                "\"status\":\"roadmap\",\"confirmed_on_droid\":false,"
                                "\"capabilities\":0,\"included\":false,"
                                "\"board_capability\":null}"));
    TEST_ASSERT_NOT_NULL(strstr(backend.sentBody,
                                "\"id\":\"chirp\",\"value\":20,\"name\":\"CHIRP Audio Trigger\","
                                "\"category\":\"sound\",\"protocol\":\"chirp_ascii_uart\","
                                "\"status\":\"supported\",\"confirmed_on_droid\":true,"
                                "\"capabilities\":127,\"included\":true,"
                                "\"board_capability\":null}"));
    // The one row that names a Board Capability Gate reports it, so a builder
    // is told which board fact a missing part turns on rather than only that it
    // is missing.
    TEST_ASSERT_NOT_NULL(
        strstr(backend.sentBody, "\"board_capability\":\"PA_CAP_DRIVE_BACKEND_HOVERBOARD\""));
}

// The member half: which families offer a choice, and what is running.
void test_components_payload_reports_the_member_setting_and_active_member() {
    const ComponentPartEntry* mp3 = componentPartById("mp3_trigger");
    TEST_ASSERT_NOT_NULL(mp3);
    configCacheSetActiveSoundMember(mp3->value);

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleComponentsGet(req);

    TEST_ASSERT_NOT_NULL(strstr(backend.sentBody,
                                "\"id\":\"sound\",\"name\":\"Sound\",\"selectable\":3,"
                                "\"member_key\":\"snd_member\",\"active_member\":\"mp3_trigger\"}"));
    // A family with one member offers no choice and says so, rather than
    // reporting a member setting nobody can act on.
    TEST_ASSERT_NOT_NULL(strstr(backend.sentBody,
                                "\"id\":\"body_controller\",\"name\":\"Body Controller\","
                                "\"selectable\":1,\"member_key\":null,\"active_member\":null}"));
}

// artoo-esp32's Foot Drive (#574): the hoverboard or the Sabertooth, so the
// family offers its member setting and reports the one bound at boot; and the
// Dome Rotation product beside it, the SyRen 10 on the Sabertooth's wire,
// which GET /api/config already reported and this route did not (#572).
void test_components_payload_reports_the_foot_drive_bound_at_boot() {
    const ComponentPartEntry* sabertooth = componentPartById(kSabertoothRegistryId);
    const ComponentPartEntry* syren = componentPartById(kSyren10RegistryId);
    TEST_ASSERT_NOT_NULL(sabertooth);
    TEST_ASSERT_NOT_NULL(syren);
    driveBindFootDriveMember(sabertooth->value, (uint8_t)FootDriveProtocol::RcPwm);
    domeRotationBindMember(syren->value, (uint8_t)DomeRotationProtocol::DePacketSerial,
                           kSabertoothBaudDefault);

    WebRequestTestBackend backend;
    WebRequest req(&backend);
    handleComponentsGet(req);

    TEST_ASSERT_NOT_NULL(strstr(backend.sentBody,
                                "\"id\":\"foot_drive\",\"name\":\"Foot Drive\",\"selectable\":2,"
                                "\"member_key\":\"ftd_member\",\"active_member\":\"sabertooth_2x32\"}"));
    TEST_ASSERT_NOT_NULL(strstr(backend.sentBody,
                                "\"id\":\"dome_rotation\",\"name\":\"Dome Rotation\",\"selectable\":2,"
                                "\"member_key\":\"drot_member\",\"active_member\":\"syren10\"}"));
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_get_returns_identity_json);
    RUN_TEST(test_post_without_name_is_rejected);
    RUN_TEST(test_post_invalid_name_is_rejected);
    RUN_TEST(test_post_overlong_name_is_rejected_not_truncated);
    RUN_TEST(test_post_valid_name_applies_and_echoes);
    RUN_TEST(test_identity_manifest_fits_fixed_budget_and_overflow_fails);
    RUN_TEST(test_identity_manifest_fits_with_longest_droid_name);
    RUN_TEST(test_identity_byte_cap_is_the_size_a_save_is_refused_above);
    RUN_TEST(test_identity_reports_the_drive_lane_from_the_pin_map);
    RUN_TEST(test_identity_protor2link_lane_carries_its_wire_contract);
    RUN_TEST(test_components_payload_carries_every_row_with_its_name);
    RUN_TEST(test_components_payload_separates_status_from_what_the_image_carries);
    RUN_TEST(test_components_payload_reports_the_member_setting_and_active_member);
    RUN_TEST(test_components_payload_reports_the_foot_drive_bound_at_boot);
    return UNITY_END();
}
