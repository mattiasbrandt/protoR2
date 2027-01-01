// =============================================================================
// test/test_native/test_status_json/test_status_json.cpp
//
// The /api/status document at its worst case fits the buffer both senders
// build it in (STATUS_JSON_BUFFER_BYTES, include/status_json.h; #428).
//
// Past that buffer a droid answers {"ok":false,"error":"status payload
// overflow"} instead of its status, and the dashboard loses every reading at
// once. The document grows with every component a builder switches on, so the
// droid most likely to hit it is the fully built one.
//
// "Worst case" is every component flag on and every value at its longest:
//   - integers at the limit of the type they are read from, as a 32-bit
//     target prints them (long and unsigned long are 32 bits on both chips);
//   - enums at their longest word, strings at their longest source: the
//     version stamps at STATUS_VERSION_STAMP_MAX - 1, OTA's last error at its
//     buffer, the Sound name at the longest Sound part in the registry, the
//     lit wires on every light-capable Output this board has;
//   - domeTargetSpeed and the Dome Rotation sent share across their -1..1
//     domain, the sent pulse at its type's bound (include/robot_state.h).
// The branches the document takes on state - RC mode and receiver states,
// drive, sound, the dome link - are swept together rather than picked by
// hand, so a branch that is longer than it looks cannot be missed.
// =============================================================================

#include <unity.h>

#include <ArduinoJson.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>

#include "aux_led.h"
#include "board_outputs.h"
#include "component_registry.h"
#include "drive_motion_test_hooks.h"  // g_test_millis
#include "heap_reading_test_hooks.h"   // g_test_heap_internal_data, g_test_heap_buffer_largest
#include "reset_reason.h"
#include "status_json.h"
#include "vesc_uart_link.h"  // vescUartLinkWord(): every footDrive.link word
#include "web_admission.h"
#include "web_event_stream.h"
#include "web_response_deadline.h"

namespace {

// Room for any document the formatter could write, so its real length is
// measured rather than cut off at the buffer under test.
constexpr size_t kUnbounded = 16384;

char g_fwVersion[STATUS_VERSION_STAMP_MAX];
char g_fsVersion[STATUS_VERSION_STAMP_MAX];

const char* longestOf(const char* a, const char* b) {
    return strlen(b) > strlen(a) ? b : a;
}

const char* longestResetReason() {
    const char* longest = "";
    for (int reason = -1; reason <= 32; ++reason) {
        longest = longestOf(longest, resetReasonName(reason));
    }
    return longest;
}

const char* longestSoundName() {
    const char* longest = "";
    for (size_t i = 0; i < COMPONENT_PART_COUNT; ++i) {
        if (COMPONENT_PARTS[i].category == COMPONENT_CATEGORY_SOUND) {
            longest = longestOf(longest, COMPONENT_PARTS[i].name);
        }
    }
    return longest;
}

SpeedPresetId longestSpeedPreset() {
    SpeedPresetId longest = normalizeSpeedPresetId(0);
    for (int value = 0; value <= UINT8_MAX; ++value) {
        const SpeedPresetId preset = normalizeSpeedPresetId((uint8_t)value);
        if (strlen(speedPresetIdToString(preset)) > strlen(speedPresetIdToString(longest))) {
            longest = preset;
        }
    }
    return longest;
}

const char* longestLedEffect() {
    const char* longest = "";
    for (int effect = 0; effect <= 255; ++effect) {
        longest = longestOf(longest, auxLedEffectToString(static_cast<AuxLedEffect>(effect)));
    }
    return longest;
}

// The ages the document prints are (uint32_t)(now - then) cast to int32_t;
// 0x80000000 is the one that prints as -2147483648, the widest.
constexpr uint32_t kWidestAge = 0x80000000u;
constexpr uint32_t kUptime = UINT32_MAX;

// The web admission and response-deadline counters the formatter reads itself,
// each at its widest.
void setCountersToTheirWidest() {
    g_webAcceptRejectHeap = UINT32_MAX;
    g_webAcceptRejectRate = UINT32_MAX;
    g_webAcceptRejectLastMs = kUptime - kWidestAge;
    g_webInflightRequests = INT32_MIN;
    g_webInflightRequestsPeak = INT32_MIN;
    g_webRefusedInflightCap = UINT32_MAX;
    g_webRefusedHeapFloor = UINT32_MAX;
    g_webRefusedHeapFloorDiag = UINT32_MAX;
    g_webSseClientsPeak = UINT32_MAX;
    g_webAcceptGuardLastUs = UINT32_MAX;
    g_webAcceptGuardMaxUs = UINT32_MAX;
    g_webAcceptRejectLargestBlock = UINT32_MAX;
    g_webAcceptMinLargestBlockSeen = kWidestAge;
    g_webRefusedSseCap = UINT32_MAX;
    g_webSseEvicted = UINT32_MAX;
    g_webSseEvictLastMs = kUptime - kWidestAge;
    g_webBusyRecoveryPagesServed = UINT32_MAX;
    g_webResponseDeadlineClosures = UINT32_MAX;
    g_webResponseDeadlineLastMs = (uint32_t)g_test_millis - kWidestAge;
    g_webSocketsAccepted = UINT32_MAX;
    g_webSocketsOpen = INT32_MIN;
    g_webSocketsOpenPeak = INT32_MIN;
    g_webSocketsUntracked = UINT32_MAX;
    g_webRequestsServed = UINT32_MAX;
    g_webResponseLastMs = UINT32_MAX;
    g_webResponseMaxMs = UINT32_MAX;
    g_webSendRetriesWindow = UINT32_MAX;
    g_webSendRetriesMemory = UINT32_MAX;
    g_webSendRetryMaxMs = UINT32_MAX;
}

// Everything the sweep below does not vary, at its longest.
// The longest name, or protocol, of any Foot Drive row in the registry.
const char* longestFootDriveField(bool name) {
    const char* longest = "";
    for (size_t i = 0; i < COMPONENT_PART_COUNT; ++i) {
        const ComponentPartEntry& part = COMPONENT_PARTS[i];
        if (part.category != COMPONENT_CATEGORY_FOOT_DRIVE) {
            continue;
        }
        const char* field = name ? part.name : part.protocol;
        if (strlen(field) > strlen(longest)) {
            longest = field;
        }
    }
    return longest;
}

// The longest footDrive.link word the VESC UART link gives (#555), from every
// state it can be in, so a new longer word widens the sweep by itself.
const char* longestFootDriveLink() {
    const VescUartLinkState states[] = {VescUartLinkState::Discovering, VescUartLinkState::Driving,
                                        VescUartLinkState::RefusedNoId, VescUartLinkState::RefusedManyIds};
    const char* longest = "";
    static VescUartLink link;
    for (VescUartLinkState state : states) {
        for (int waiting = 0; waiting < 2; ++waiting) {
            link.state = state;
            link.waitingForBoth = waiting != 0;
            const char* word = vescUartLinkWord(link);
            if (strlen(word) > strlen(longest)) {
                longest = word;
            }
        }
    }
    return longest;
}

StatusJsonInputs widestInputs() {
    StatusJsonInputs in = {};
    in.diag.estop = false;  // "false" is the longer word
    in.diag.sbusHwFailsafe = false;
    in.diag.webDriveExpired = false;
    in.diag.failsafeSource = FS_WATCHDOG_RESET;
    in.diag.failsafeTriggerCount = UINT32_MAX;
    in.diag.failsafeLastTriggerMs = UINT32_MAX;
    in.diag.failsafeLastZeroOutputMs = UINT32_MAX;
    in.diag.failsafeLastTriggerToZeroMs = UINT32_MAX;
    in.diag.failsafeLastWatchdogMs = UINT32_MAX;
    in.diag.failsafeLastTriggerSource = FS_WATCHDOG_RESET;
    in.domeBearing = {true, 359.9f};  // "believed" and five digits are the longest
    in.webControlEnabled = false;
    in.speedLimitMax = INT16_MIN;
    in.speedPresetActive = longestSpeedPreset();
    in.stationary = false;
    in.uptimeMs = kUptime;
    in.heapFree = UINT32_MAX;
    in.heapMin = UINT32_MAX;
    in.heapLargestBlock = UINT32_MAX;
    in.heapLargest8bit = UINT32_MAX;
    in.failedAllocs = UINT32_MAX;
    in.sseClients = UINT32_MAX;
    in.firmwareVersion = g_fwVersion;
    in.fsVersion = g_fsVersion;
    in.resetReason = longestResetReason();
    in.otaActive = false;
    in.otaProgressPct = UINT8_MAX;
    memset(in.otaLastError, 'e', sizeof(in.otaLastError) - 1);
    in.wifiRssi = INT32_MIN;
    in.wifiConnected = false;
    in.wifiClientConnected = false;
    in.littleFsReady = false;
    in.enableArm1 = in.enableArm2 = true;
    in.enableAux1 = in.enableAux2 = in.enableAux3 = true;
    in.enableRcCh1 = in.enableRcCh2 = in.enableRcCh3 = true;
    in.enableRcCh4 = in.enableRcCh5 = in.enableRcCh6 = true;
    in.enableS1Hoverboard = in.enableS2Sound = in.enableS3DomeCtrl = true;
    in.enableDome = true;
    in.audioLinkOk = false;
    in.sound.driver = longestSoundName();
    in.sleepMode = false;
    in.activeMood = UINT8_MAX;
    in.sleepSinceMs = UINT32_MAX;
    for (size_t i = 0; i < BOARD_OUTPUT_COUNT; ++i) {
        if (!BOARD_OUTPUTS[i].lightCapable) {
            continue;
        }
        LitWireReading& wire = in.litWires[in.litWireCount++];
        wire.id = BOARD_OUTPUTS[i].id;
        wire.r = wire.g = wire.b = UINT8_MAX;
        wire.effect = longestLedEffect();
        wire.available = false;
    }
    in.arm1TargetUs = UINT16_MAX;
    in.arm2TargetUs = UINT16_MAX;
    in.sbus1LostFrameCount = UINT32_MAX;
    in.sbus2LostFrameCount = UINT32_MAX;
    in.queueOverflowCount = UINT32_MAX;
    in.domeHbRx = UINT32_MAX;
    in.bodyHbTx = UINT32_MAX;
    in.domeRxOverflowCount = UINT32_MAX;
    in.domeRxUnknownCount = UINT32_MAX;
    // What the dome says it is, at its widest (#639): the longer firmware
    // word, "false", a full version, the longest WiFi word, a full address,
    // and both ages at their widest.
    in.domePeer.seen = true;
    in.domePeer.firmware = "protor2astropixels";
    in.domePeer.servesSections = false;
    memset(in.domePeer.version, '9', sizeof(in.domePeer.version) - 1);
    in.domePeer.wifi = DomeLinkWifi::kNoIp;
    in.domePeer.addressKnown = true;
    in.domePeer.address = UINT32_MAX;
    in.domePeer.addressAgeMs = UINT32_MAX;
    in.domeWifiShare.word = "idle";
    in.domeWifiShare.hasAge = true;
    in.domeWifiShare.ageMs = UINT32_MAX;
    in.fbValid = true;
    in.fbBatteryRaw = INT16_MIN;
    in.fbBoardTempRaw = INT16_MIN;
    in.fbSpeedR = INT16_MIN;
    in.fbSpeedL = INT16_MIN;
    in.fbCurrentL = INT16_MIN;
    in.fbCurrentR = INT16_MIN;
    // Both kill switches reported, and off: "false" is the longer word (#545).
    in.fbKillReported = true;
    in.fbKillL = false;
    in.fbKillR = false;
    // The Foot Drive at its widest (#545): the longest Foot Drive name in the
    // registry, a protocol as long as the longest Foot Drive row's (the
    // backend profiles' own are shorter), and "false".
    in.footDriveName = longestFootDriveField(true);
    in.footDriveProtocol = longestFootDriveField(false);
    in.footDriveReportsFeedback = false;
    in.footDriveLink = longestFootDriveLink();  // #555
    // A recorded run with the longest name its record holds and the widest
    // start time; "false" is the longer word (#451).
    in.seqRun.valid = true;
    in.seqRun.running = false;
    in.seqRun.startMs = UINT32_MAX;
    memset(in.seqRun.name, 'X', sizeof(in.seqRun.name) - 1);
    return in;
}

}  // namespace

void setUp(void) {
    memset(g_fwVersion, 'v', sizeof(g_fwVersion) - 1);
    memset(g_fsVersion, 'f', sizeof(g_fsVersion) - 1);
    g_test_millis = 1000;
    setCountersToTheirWidest();
    g_test_heap_internal_data = {262144, 262144, 262144};
    g_test_heap_buffer_largest = 262144;
}

void tearDown(void) {
}

void test_the_worst_case_status_document_fits_its_buffer(void) {
    static char unbounded[kUnbounded];
    static char bounded[STATUS_JSON_BUFFER_BYTES];
    static char worst[kUnbounded];
    size_t worstLength = 0;
    StatusJsonInputs worstIn = {};

    const RcInputMode modes[] = {RC_INPUT_STANDARD_PWM, RC_INPUT_SINGLE_SBUS, RC_INPUT_ELRS,
                                 RC_INPUT_DUAL_SBUS};
    const AudioRxStatus rxStates[] = {AUDIO_RX_AVAILABLE, AUDIO_RX_BLOCKED_BY_DOME_UART,
                                      AUDIO_RX_NO_RESPONSE, AUDIO_RX_UNKNOWN};
    const DomeLinkTransport transports[] = {DOME_LINK_TRANSPORT_UART, DOME_LINK_TRANSPORT_WIFI,
                                            DOME_LINK_TRANSPORT_DISCONNECTED};
    const DomeUartOwner owners[] = {DOME_UART_NONE, DOME_UART_DOME, DOME_UART_AUDIO};
    // Never seen, seen within the 5 s the link counts as connected, and seen
    // long enough ago that its age prints at its widest.
    const uint32_t domeSeen[] = {0, kUptime - 4999u, kUptime - kWidestAge};

    StatusJsonInputs in = widestInputs();
    for (RcInputMode mode : modes) {
        in.rcInputMode = mode;
        for (unsigned rc = 0; rc < 32; ++rc) {
            in.singleSbusUseCh2 = rc & 1u;
            in.lastSbus1Ms = (rc & 2u) ? 1u : 0u;
            in.diag.sbusSignalLost = rc & 4u;
            in.lastSbus2Ms = (rc & 8u) ? 1u : 0u;
            in.sbus2SignalLost = rc & 16u;
            for (unsigned motion = 0; motion < 4; ++motion) {
                in.driveSpeed = (motion & 1u) ? INT16_MIN : 0;
                in.driveSteer = (motion & 1u) ? INT16_MIN : 0;
                in.domeTargetSpeed = (motion & 2u) ? -1.0f : 0.0f;
                // What Dome Rotation sent (#504): the full share the other way
                // and the pulse at its type's bound, the widest both print.
                in.domeRotationSentShare = (motion & 2u) ? -1.0f : 0.0f;
                in.domeRotationPulseUs = (motion & 2u) ? UINT16_MAX : 0u;
                for (unsigned sound = 0; sound < 4; ++sound) {
                    in.sound.on = sound & 1u;
                    in.audioActive = sound & 2u;
                    for (AudioRxStatus rx : rxStates) {
                        in.audioRxStatus = rx;
                        for (DomeLinkTransport transport : transports) {
                            in.domeActiveTransport = transport;
                            for (DomeUartOwner owner : owners) {
                                in.domeUartOwner = owner;
                                for (uint32_t seen : domeSeen) {
                                    in.domeLastSeenMs = seen;
                                    formatStatusJson(unbounded, sizeof(unbounded), in);
                                    const size_t length = strlen(unbounded);
                                    if (length > worstLength) {
                                        worstLength = length;
                                        memcpy(worst, unbounded, length + 1);
                                        worstIn = in;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // The widest document is well-formed JSON, so the sweep measured the
    // document and not an overflow answer.
    JsonDocument doc;
    TEST_ASSERT_TRUE_MESSAGE(deserializeJson(doc, worst) == DeserializationError::Ok,
                             "the widest status document is not valid JSON");
    TEST_ASSERT_FALSE(doc["estop"].isNull());

    char message[96];
    snprintf(message, sizeof(message), "widest status document is %u B plus its terminator",
             (unsigned)worstLength);
    TEST_ASSERT_LESS_THAN_UINT32_MESSAGE((uint32_t)STATUS_JSON_BUFFER_BYTES,
                                         (uint32_t)worstLength, message);
    // Bound by the buffer, the builder writes that same document whole rather
    // than its overflow answer.
    TEST_ASSERT_TRUE_MESSAGE(formatStatusJson(bounded, sizeof(bounded), worstIn), message);
    TEST_ASSERT_EQUAL_STRING(worst, bounded);
}

// The footDrive object carries the bound backend's link word where it keeps
// one, and no "link" key where it does not (#555).
void test_the_foot_drive_link_word_is_published_only_where_the_backend_keeps_one(void) {
    static char out[STATUS_JSON_BUFFER_BYTES];
    StatusJsonInputs in = widestInputs();
    in.footDriveName = "Flipsky Mini V6 MK5";
    in.footDriveProtocol = "vesc_uart";
    in.footDriveReportsFeedback = true;
    in.footDriveLink = "waiting_both";
    TEST_ASSERT_TRUE(formatStatusJson(out, sizeof(out), in));
    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, out) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_STRING("waiting_both", doc["footDrive"]["link"].as<const char*>());
    TEST_ASSERT_TRUE(doc["footDrive"]["reportsFeedback"].as<bool>());

    in.footDriveLink = nullptr;
    TEST_ASSERT_TRUE(formatStatusJson(out, sizeof(out), in));
    doc.clear();
    TEST_ASSERT_TRUE(deserializeJson(doc, out) == DeserializationError::Ok);
    TEST_ASSERT_TRUE(doc["footDrive"].is<JsonObject>());
    TEST_ASSERT_FALSE(doc["footDrive"]["link"].is<const char*>());
    TEST_ASSERT_EQUAL_STRING("vesc_uart", doc["footDrive"]["protocol"].as<const char*>());
}

// Each heap key publishes one named reading (#381): heapFree, heapMin and
// heapLargestBlock the Internal Data Heap, heapLargest8bit the Buffer Reading.
// heapLargestBlock read a third mask here once, so the same key meant two
// things on /api/status and /api/health. The values are distinct and the
// Buffer Reading is P4-sized, so a key wired to the wrong reading shows.
void test_the_heap_keys_publish_their_readings(void) {
    g_test_heap_internal_data = {41000, 38000, 30000};
    g_test_heap_buffer_largest = 4000000;

    StatusJsonInputs in = widestInputs();
    captureStatusHeapReadings(&in);
    static char body[kUnbounded];
    TEST_ASSERT_TRUE(formatStatusJson(body, sizeof(body), in));

    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, body) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_UINT32(41000, doc["heapFree"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(38000, doc["heapMin"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(30000, doc["heapLargestBlock"].as<uint32_t>());
    TEST_ASSERT_EQUAL_UINT32(4000000, doc["heapLargest8bit"].as<uint32_t>());
}

// In ELRS mode the controller reads no receiver (include/robot_state.h,
// RC_INPUT_ELRS), so every RC channel is standby - not the SBUS branches'
// not_seen, which told a builder on the #355 bench that the droid was waiting
// for an SBUS frame it will never read. All six say the one ELRS line: rcCh3..6
// said "elrs routing is configurable via /api/config" before.
void test_modes_that_read_nothing_have_rc_channels_standby_without_sbus_words(void) {
    // ELRS, and no radio fitted at all: neither mode reads a wire, so a
    // channel left switched on is standby - never "waiting for first frame",
    // which says a receiver we listen to has not been heard (#402).
    for (RcInputMode mode : {RC_INPUT_ELRS, RC_INPUT_NOT_FITTED}) {
        StatusJsonInputs in = widestInputs();
        in.rcInputMode = mode;
        in.lastSbus1Ms = 0;
        in.lastSbus2Ms = 0;
        static char body[kUnbounded];
        TEST_ASSERT_TRUE(formatStatusJson(body, sizeof(body), in));

        JsonDocument doc;
        TEST_ASSERT_TRUE(deserializeJson(doc, body) == DeserializationError::Ok);
        const char* idleDetail = doc["rcCh1"]["detail"].as<const char*>();
        TEST_ASSERT_NOT_NULL(idleDetail);
        TEST_ASSERT_NULL_MESSAGE(strstr(idleDetail, "SBUS"), idleDetail);
        for (const char* key : {"rcCh1", "rcCh2", "rcCh3", "rcCh4", "rcCh5", "rcCh6"}) {
            TEST_ASSERT_EQUAL_STRING_MESSAGE("standby", doc[key]["state"].as<const char*>(), key);
            TEST_ASSERT_EQUAL_STRING_MESSAGE(idleDetail, doc[key]["detail"].as<const char*>(), key);
        }
    }
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_the_worst_case_status_document_fits_its_buffer);
    RUN_TEST(test_the_heap_keys_publish_their_readings);
    RUN_TEST(test_the_foot_drive_link_word_is_published_only_where_the_backend_keeps_one);
    RUN_TEST(test_modes_that_read_nothing_have_rc_channels_standby_without_sbus_words);
    return UNITY_END();
}
