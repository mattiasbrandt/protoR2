// =============================================================================
// test/test_native/test_dome_wifi_share/test_dome_wifi_share.cpp
//
// The WiFi share, both sides (ADR 0072 point 13). The body, on the builder's
// press, sends the WiFi name and password of the network it is on, to a
// protoR2astropixels dome only, over the slip ring only, and no answer or log
// carries them (include/dome_wifi_share.h, POST /api/dome/wifi-share). The
// dome takes #PAWF from the slip ring's linked body only, stores a good share
// as its station network and answers #APWF,ok, drops a bad one and answers
// #APWF,bad, and keeps no copy of the line anywhere
// (astropixels/src/link/wifi_share.h).
// =============================================================================
#include <unity.h>

#include <string.h>

#include "../../../astropixels/src/link/line_reader.h"
#include "../../../astropixels/src/link/line_table.h"
#include "../../../astropixels/src/link/link_rules.h"
#include "../../../astropixels/src/link/wifi_share.h"
#include "../../../astropixels/src/net/wifi_rules.h"
#include "api_dome.h"
#include "config_cache.h"
#include "dome_link.h"
#include "dome_link_arbiter.h"
#include "dome_link_lines.h"
#include "marcduino_test_hooks.h"  // the DomeLinkTask stand-ins the share route reads
#include "dome_wifi_share.h"
#include "drive_motion_test_hooks.h"  // g_test_millis
#include "log_buffer_test_hooks.h"    // the log sink, to read what was logged
#include "logging.h"                 // paCurrentLogLevel()
#include "robot_state.h"
#include "web_request_test_backend.h"

namespace {

const char kStaSsid[] = "Droid Net";
const char kStaPassword[] = "station-secret";
const char kApSsid[] = "ArtooHost";
const char kApPassword[] = "hosted-secret";
// The hex the SSID goes out in: "Droid Net".
const char kStaSsidHex[] = "44726f6964204e6574";

constexpr uint32_t kNow = 100000;

WifiConfig bodyWifi(WifiMode mode) {
    WifiConfig wifi = {};
    wifi.provisioned = true;
    wifi.mode = mode;
    strcpy(wifi.sta_ssid, kStaSsid);
    strcpy(wifi.sta_password, kStaPassword);
    strcpy(wifi.ap_ssid, kApSsid);
    strcpy(wifi.ap_password, kApPassword);
    return wifi;
}

// Everything the body's log sink holds now, as one string.
const char* loggedText() {
    static char text[LOG_RING_MAX_LINES * LOG_LINE_MAX];
    logBufferCopy(&g_test_log_sink_buffer, text, sizeof(text));
    return text;
}

void clearLog() {
    logBufferInit(&g_test_log_sink_buffer, g_test_log_sink_storage, LOG_RING_MAX_LINES);
}

// Every line of a body share, as DomeLinkTask writes them.
struct BodyShare {
    char lines[kDomeLinkShareLinesMax + 1][kDomeLinkLineMax + 1];
    size_t count;
};

BodyShare runBodyShare() {
    BodyShare out = {};
    DomeWifiShare share = {};
    domeWifiShareStart(share, kNow);
    while (domeWifiShareLineDue(share) && out.count <= kDomeLinkShareLinesMax) {
        const size_t len = domeWifiShareNextLine(share, out.lines[out.count], sizeof(out.lines[0]), kNow);
        TEST_ASSERT_GREATER_THAN(0, len);
        out.count++;
    }
    TEST_ASSERT_EQUAL_INT((int)DomeWifiShareState::kSent, (int)share.state);
    return out;
}

// Reads a body share back into what it carries.
void readBack(const BodyShare& share, char* ssid, char* password) {
    size_t ssidLen = 0;
    size_t passwordLen = 0;
    for (size_t i = 0; i < share.count; i++) {
        DomeLinkPaWf part = {};
        TEST_ASSERT_TRUE_MESSAGE(domeLinkReadPaWf(share.lines[i], &part), share.lines[i]);
        if (part.part == DomeLinkSharePart::kSsid) {
            memcpy(ssid + ssidLen, part.bytes, part.len);
            ssidLen += part.len;
        } else if (part.part == DomeLinkSharePart::kPassword) {
            memcpy(password + passwordLen, part.bytes, part.len);
            passwordLen += part.len;
        }
    }
    ssid[ssidLen] = '\0';
    password[passwordLen] = '\0';
}

int postShare(WebRequestTestBackend& backend) {
    WebRequest req(&backend);
    handleDomeWifiSharePost(req);
    return backend.sentCode;
}

// --- The dome's side ------------------------------------------------------------

DomeWifiShareAssembly s_assembly;

// A #PAWF line handed to the dome's line table, as from the slip ring's linked
// body unless said otherwise.
DomeLineAnswer domeTakes(const char* line, DomeLineEffects* fx, uint32_t nowMs = kNow,
                         DomeLineSource source = DomeLineSource::kSerial, bool fromBody = true) {
    *fx = DomeLineEffects{};
    DomeLineContext ctx = {};
    ctx.source = source;
    ctx.fromBody = fromBody;
    ctx.effects = fx;
    ctx.nowMs = nowMs;
    ctx.share = &s_assembly;
    return domeLineDispatch(kDomeLineRows, kDomeLineRowCount, ctx, line);
}

// The lines of a share of ssid and password, as the body writes them.
size_t shareLines(const char* ssid, const char* password, char lines[][kDomeLinkLineMax + 1]) {
    const size_t count = domeLinkShareLineCount(strlen(ssid), strlen(password));
    for (size_t i = 1; i <= count; i++) {
        TEST_ASSERT_GREATER_THAN(0, domeLinkWritePaWf(lines[i - 1], kDomeLinkLineMax + 1, i, ssid, strlen(ssid),
                                                      password, strlen(password)));
    }
    return count;
}

// Nothing of a share's values is left in the assembly: its name, its
// password and their lengths.
bool holdsNoValue(const DomeWifiShareAssembly& a) {
    const uint8_t* ssid = reinterpret_cast<const uint8_t*>(a.ssid);
    const uint8_t* password = reinterpret_cast<const uint8_t*>(a.password);
    for (size_t i = 0; i < sizeof(a.ssid); i++) {
        if (ssid[i] != 0) {
            return false;
        }
    }
    for (size_t i = 0; i < sizeof(a.password); i++) {
        if (password[i] != 0) {
            return false;
        }
    }
    return a.ssidLen == 0 && a.passwordLen == 0 && !a.active;
}

bool allZero(const void* buffer, size_t size) {
    const uint8_t* p = static_cast<const uint8_t*>(buffer);
    for (size_t i = 0; i < size; i++) {
        if (p[i] != 0) {
            return false;
        }
    }
    return true;
}

}  // namespace

void setUp(void) {
    robotState = RobotState{};
    robotState.domeActiveTransport = DOME_LINK_TRANSPORT_UART;
    g_test_millis = kNow;
    g_test_dome_peer_takes_line = true;
    g_test_dome_share_requests = 0;
    g_test_dome_share = DomeWifiShare{};
    WifiConfig wifi = bodyWifi(WifiMode::CLIENT);
    configCacheSetActiveWifi(wifi);
    configCacheSetActiveWifiRecovery(false);
    s_assembly = DomeWifiShareAssembly{};
    clearLog();
}

void tearDown(void) {
}

// --- The body: the route ------------------------------------------------------

void test_the_route_starts_a_share_for_a_protor2astropixels_dome_on_the_slip_ring(void) {
    WebRequestTestBackend backend;
    TEST_ASSERT_EQUAL_INT(200, postShare(backend));
    TEST_ASSERT_EQUAL_UINT(1, g_test_dome_share_requests);
    TEST_ASSERT_NULL(strstr(backend.sentBody, kStaSsid));
    TEST_ASSERT_NULL(strstr(backend.sentBody, kStaPassword));
}

void test_the_route_refuses_without_the_dome_off_the_slip_ring_or_unprovisioned(void) {
    // Not a protoR2astropixels dome (AstroPixelsPlus, or none heard lately).
    g_test_dome_peer_takes_line = false;
    WebRequestTestBackend notTaken;
    TEST_ASSERT_EQUAL_INT(409, postShare(notTaken));
    g_test_dome_peer_takes_line = true;

    // On WiFi: a dome heard only by WiFi does not take a share either
    // (include/dome_peer.h), and the reason given is the transport.
    robotState.domeActiveTransport = DOME_LINK_TRANSPORT_WIFI;
    g_test_dome_peer_takes_line = false;
    WebRequestTestBackend onWifi;
    TEST_ASSERT_EQUAL_INT(409, postShare(onWifi));
    TEST_ASSERT_NOT_NULL(strstr(onWifi.sentBody, "needs the slip ring"));
    g_test_dome_peer_takes_line = true;
    robotState.domeActiveTransport = DOME_LINK_TRANSPORT_UART;

    // Unprovisioned, and in recovery.
    WifiConfig wifi = bodyWifi(WifiMode::CLIENT);
    wifi.provisioned = false;
    configCacheSetActiveWifi(wifi);
    WebRequestTestBackend unprovisioned;
    TEST_ASSERT_EQUAL_INT(409, postShare(unprovisioned));
    configCacheSetActiveWifi(bodyWifi(WifiMode::CLIENT));
    configCacheSetActiveWifiRecovery(true);
    WebRequestTestBackend recovery;
    TEST_ASSERT_EQUAL_INT(409, postShare(recovery));
    configCacheSetActiveWifiRecovery(false);

    // While one is still being sent.
    g_test_dome_share.state = DomeWifiShareState::kSending;
    WebRequestTestBackend sending;
    TEST_ASSERT_EQUAL_INT(409, postShare(sending));

    TEST_ASSERT_EQUAL_UINT(0, g_test_dome_share_requests);
    const char* const answers[] = {notTaken.sentBody, onWifi.sentBody, unprovisioned.sentBody, recovery.sentBody,
                                   sending.sentBody};
    for (const char* answer : answers) {
        TEST_ASSERT_NULL(strstr(answer, kStaSsid));
        TEST_ASSERT_NULL(strstr(answer, kStaPassword));
        TEST_ASSERT_NULL(strstr(answer, kApSsid));
        TEST_ASSERT_NULL(strstr(answer, kApPassword));
    }
}

// --- The body: the lines --------------------------------------------------------

void test_a_station_body_shares_its_station_network(void) {
    const BodyShare share = runBodyShare();
    char ssid[kDomeLinkShareSsidMax + 1];
    char password[kDomeLinkSharePasswordMax + 1];
    readBack(share, ssid, password);
    TEST_ASSERT_EQUAL_STRING(kStaSsid, ssid);
    TEST_ASSERT_EQUAL_STRING(kStaPassword, password);
}

void test_an_access_point_body_shares_the_network_it_hosts(void) {
    configCacheSetActiveWifi(bodyWifi(WifiMode::STANDALONE_AP));
    const BodyShare share = runBodyShare();
    char ssid[kDomeLinkShareSsidMax + 1];
    char password[kDomeLinkSharePasswordMax + 1];
    readBack(share, ssid, password);
    TEST_ASSERT_EQUAL_STRING(kApSsid, ssid);
    TEST_ASSERT_EQUAL_STRING(kApPassword, password);
}

void test_the_lines_are_at_most_seven_of_52_characters_ending_with_the_crc_line(void) {
    WifiConfig wifi = bodyWifi(WifiMode::CLIENT);
    memset(wifi.sta_ssid, 'S', WIFI_SSID_MAX_LEN);
    wifi.sta_ssid[WIFI_SSID_MAX_LEN] = '\0';
    memset(wifi.sta_password, 'P', WIFI_PASSWORD_MAX_LEN);
    wifi.sta_password[WIFI_PASSWORD_MAX_LEN] = '\0';
    configCacheSetActiveWifi(wifi);
    const BodyShare share = runBodyShare();
    TEST_ASSERT_EQUAL_size_t(7, share.count);
    for (size_t i = 0; i < share.count; i++) {
        TEST_ASSERT_LESS_OR_EQUAL_size_t(52, strlen(share.lines[i]));
    }
    DomeLinkPaWf last = {};
    TEST_ASSERT_TRUE(domeLinkReadPaWf(share.lines[share.count - 1], &last));
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSharePart::kEnd, (int)last.part);
    TEST_ASSERT_EQUAL_UINT32(domeLinkShareCrc(wifi.sta_ssid, WIFI_SSID_MAX_LEN, wifi.sta_password,
                                              WIFI_PASSWORD_MAX_LEN),
                             last.crc);
}

void test_nothing_of_a_share_goes_over_udp(void) {
    // On WiFi the Arbiter never sends a share line, and gives the share up.
    DomeLinkArbiterState s = {};
    DomeLinkArbiterInputs in = {};
    in.nowMs = 6000;
    in.staConnected = true;
    in.peerKnown = true;
    in.shareLineDue = true;
    const DomeLinkArbiterActions a = domeLinkArbiterStep(s, in);
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_WIFI, (int)a.txRoute);
    for (uint8_t i = 0; i < a.sendCount; i++) {
        TEST_ASSERT_TRUE(a.sends[i] != DomeLinkSend::kShareLine);
    }
    TEST_ASSERT_TRUE(a.abortShare);
    DomeWifiShare share = {};
    domeWifiShareStart(share, kNow);
    domeWifiShareGiveUp(share, kNow, "test");
    TEST_ASSERT_EQUAL_INT((int)DomeWifiShareState::kBad, (int)share.state);
}

void test_a_captured_log_of_the_whole_share_holds_neither_the_ssids_hex_nor_the_password(void) {
    TEST_ASSERT_EQUAL_UINT8(PA_LOG_LEVEL_DEBUG, paCurrentLogLevel());
    WebRequestTestBackend backend;
    TEST_ASSERT_EQUAL_INT(200, postShare(backend));
    const BodyShare share = runBodyShare();
    TEST_ASSERT_GREATER_THAN(0, share.count);
    const char* logged = loggedText();
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(logged, "WiFi settings sent to the Dome Controller"), logged);
    TEST_ASSERT_NULL(strstr(logged, kStaSsidHex));
    TEST_ASSERT_NULL(strstr(logged, kStaPassword));
    TEST_ASSERT_NULL(strstr(logged, "#PAWF"));
}

// --- The dome -----------------------------------------------------------------

void test_a_good_share_from_the_slip_ring_is_stored_and_answered_ok(void) {
    char lines[kDomeLinkShareLinesMax][kDomeLinkLineMax + 1];
    const size_t count = shareLines(kStaSsid, kStaPassword, lines);
    DomeLineEffects fx = {};
    for (size_t i = 0; i < count; i++) {
        const DomeLineAnswer answer = domeTakes(lines[i], &fx, kNow + (uint32_t)i * 10);
        TEST_ASSERT_EQUAL_INT_MESSAGE((int)DomeResult::kOk, (int)answer.result, lines[i]);
        TEST_ASSERT_TRUE(fx.wipeLine);
        TEST_ASSERT_EQUAL(i + 1 == count, fx.shareComplete);
        TEST_ASSERT_FALSE(fx.shareDropped);
    }

    // The store the network task writes it to: the station, with both.
    DomeNetChange change = {};
    domeWifiShareChangeOf(s_assembly, &change);
    domeWifiShareAssemblyWipe(s_assembly);
    DomeNetSettings settings = {};
    settings.mode = DomeWifiMode::kAccessPoint;
    TEST_ASSERT_TRUE(domeNetChangeApply(settings, change));
    domeWipe(&change, sizeof(change));
    TEST_ASSERT_EQUAL_INT((int)DomeWifiMode::kStation, (int)settings.mode);
    TEST_ASSERT_EQUAL_STRING(kStaSsid, settings.ssid);
    TEST_ASSERT_EQUAL_STRING(kStaPassword, settings.password);

    char answer[kDomeLinkLineMax + 1];
    TEST_ASSERT_GREATER_THAN(0, domeLinkWriteApWf(answer, sizeof(answer), true));
    TEST_ASSERT_EQUAL_STRING("#APWF,ok", answer);
}

void test_an_open_network_is_shared_with_no_password(void) {
    char lines[kDomeLinkShareLinesMax][kDomeLinkLineMax + 1];
    const size_t count = shareLines("OpenNet", "", lines);
    TEST_ASSERT_EQUAL_size_t(2, count);
    DomeLineEffects fx = {};
    for (size_t i = 0; i < count; i++) {
        domeTakes(lines[i], &fx);
    }
    TEST_ASSERT_TRUE(fx.shareComplete);
    DomeNetChange change = {};
    domeWifiShareChangeOf(s_assembly, &change);
    TEST_ASSERT_TRUE(change.passwordGiven);
    TEST_ASSERT_EQUAL_STRING("", change.password);
}

void test_a_wrong_crc_a_gap_or_a_missing_part_is_dropped_and_stores_nothing(void) {
    char lines[kDomeLinkShareLinesMax][kDomeLinkLineMax + 1];
    const size_t count = shareLines(kStaSsid, kStaPassword, lines);
    TEST_ASSERT_EQUAL_size_t(3, count);
    DomeLineEffects fx = {};

    // A wrong CRC.
    domeTakes(lines[0], &fx);
    domeTakes(lines[1], &fx);
    TEST_ASSERT_EQUAL_INT((int)DomeResult::kBadValue, (int)domeTakes("#PAWF,3,3,end,00000000", &fx).result);
    TEST_ASSERT_TRUE(fx.shareDropped);
    TEST_ASSERT_FALSE(fx.shareComplete);
    TEST_ASSERT_TRUE(holdsNoValue(s_assembly));

    // A missing part: the password line never came.
    domeTakes(lines[0], &fx);
    domeTakes(lines[2], &fx);
    TEST_ASSERT_TRUE(fx.shareDropped);
    TEST_ASSERT_FALSE(fx.shareComplete);
    TEST_ASSERT_TRUE(holdsNoValue(s_assembly));

    // A gap of more than 5 s between two lines.
    domeTakes(lines[0], &fx, kNow);
    domeTakes(lines[1], &fx, kNow + kDomeWifiShareGapMs + 1);
    TEST_ASSERT_TRUE(fx.shareDropped);
    TEST_ASSERT_TRUE(holdsNoValue(s_assembly));

    // And a share that stops: the link pass drops it once 5 s passed.
    domeTakes(lines[0], &fx, kNow);
    TEST_ASSERT_FALSE(domeWifiShareExpire(s_assembly, kNow + kDomeWifiShareGapMs));
    TEST_ASSERT_TRUE(domeWifiShareExpire(s_assembly, kNow + kDomeWifiShareGapMs + 1));
    TEST_ASSERT_TRUE(holdsNoValue(s_assembly));
    TEST_ASSERT_FALSE(domeWifiShareExpire(s_assembly, kNow + 2 * kDomeWifiShareGapMs));

    char answer[kDomeLinkLineMax + 1];
    TEST_ASSERT_GREATER_THAN(0, domeLinkWriteApWf(answer, sizeof(answer), false));
    TEST_ASSERT_EQUAL_STRING("#APWF,bad", answer);
}

void test_a_new_first_line_starts_the_share_again(void) {
    char lines[kDomeLinkShareLinesMax][kDomeLinkLineMax + 1];
    const size_t count = shareLines(kStaSsid, kStaPassword, lines);
    DomeLineEffects fx = {};
    domeTakes(lines[0], &fx);
    domeTakes(lines[1], &fx);
    for (size_t i = 0; i < count; i++) {
        domeTakes(lines[i], &fx);
    }
    TEST_ASSERT_TRUE(fx.shareComplete);
}

void test_pawf_from_udp_usb_or_api_cmd_is_blocked_needing_the_slip_ring(void) {
    char lines[kDomeLinkShareLinesMax][kDomeLinkLineMax + 1];
    shareLines(kStaSsid, kStaPassword, lines);
    const DomeLineSource others[] = {DomeLineSource::kUdp, DomeLineSource::kUsb, DomeLineSource::kApiCmd};
    for (DomeLineSource source : others) {
        DomeLineEffects fx = {};
        // Even from the body's own address: only the slip ring carries a share.
        const DomeLineAnswer answer = domeTakes(lines[0], &fx, kNow, source, /*fromBody=*/true);
        TEST_ASSERT_EQUAL_INT((int)DomeResult::kBlocked, (int)answer.result);
        TEST_ASSERT_EQUAL_STRING("needs the slip ring", domeWhyWord(answer.why));
        TEST_ASSERT_FALSE(s_assembly.active);
        TEST_ASSERT_TRUE(holdsNoValue(s_assembly));
    }
    // And from the slip ring while the body's heartbeat is not fresh there.
    DomeLineEffects fx = {};
    const DomeLineAnswer stale = domeTakes(lines[0], &fx, kNow, DomeLineSource::kSerial, /*fromBody=*/false);
    TEST_ASSERT_EQUAL_INT((int)DomeResult::kBlocked, (int)stale.result);
    TEST_ASSERT_TRUE(holdsNoValue(s_assembly));
}

void test_the_buffer_is_wiped_after_either_outcome_and_no_log_line_holds_the_values(void) {
    char lines[kDomeLinkShareLinesMax][kDomeLinkLineMax + 1];
    const size_t count = shareLines(kStaSsid, kStaPassword, lines);
    DomeLineEffects fx = {};
    for (size_t i = 0; i < count; i++) {
        domeTakes(lines[i], &fx);
    }
    TEST_ASSERT_TRUE(fx.shareComplete);
    DomeNetChange change = {};
    domeWifiShareChangeOf(s_assembly, &change);
    domeWifiShareAssemblyWipe(s_assembly);
    TEST_ASSERT_TRUE(holdsNoValue(s_assembly));
    domeWipe(&change, sizeof(change));
    TEST_ASSERT_TRUE(allZero(&change, sizeof(change)));

    const char* logged = loggedText();
    TEST_ASSERT_NULL(strstr(logged, kStaSsid));
    TEST_ASSERT_NULL(strstr(logged, kStaSsidHex));
    TEST_ASSERT_NULL(strstr(logged, kStaPassword));
    TEST_ASSERT_NULL(strstr(logged, "#PAWF"));
}

void test_no_reader_keeps_the_text_of_a_pawf_line(void) {
    char lines[kDomeLinkShareLinesMax][kDomeLinkLineMax + 1];
    shareLines(kStaSsid, kStaPassword, lines);

    // The slip ring's reader: without a wipe, a shorter line after it would
    // leave its tail behind.
    DomeLineReader reader = {};
    domeLineReaderDropLeadingNoise(reader);
    DomeLineFeed feed = DomeLineFeed::kNone;
    for (const char* c = lines[1]; *c != '\0'; c++) {
        feed = domeLineReaderPut(reader, *c);
    }
    feed = domeLineReaderPut(reader, '\r');
    TEST_ASSERT_EQUAL_INT((int)DomeLineFeed::kLine, (int)feed);
    DomeLineEffects fx = {};
    domeTakes(reader.line, &fx);
    TEST_ASSERT_TRUE(fx.wipeLine);
    domeLineReaderWipe(reader);
    TEST_ASSERT_TRUE(allZero(reader.line, sizeof(reader.line)));

    // A shorter line after it reads whole, and nothing of the share is left.
    for (const char* c = ":OP01\r"; *c != '\0'; c++) {
        domeLineReaderPut(reader, *c);
    }
    TEST_ASSERT_EQUAL_STRING(":OP01", reader.line);
    TEST_ASSERT_TRUE(allZero(reader.line + 6, sizeof(reader.line) - 6));

    // A UDP packet's own reader keeps nothing once the packet is split.
    uint8_t packet[kDomeLinkLineMax + 2];
    const size_t len = strlen(lines[1]);
    memcpy(packet, lines[1], len);
    packet[len] = '\r';
    struct Seen {
        bool pawf;
    } seen = {};
    domeLinePacketSplit(
        packet, len + 1, false,
        [](const char* line, void* ctx) { static_cast<Seen*>(ctx)->pawf = domeLinkHeadIs(line, kDomeLinkHeadPaWf); },
        &seen);
    TEST_ASSERT_TRUE(seen.pawf);
}

void test_one_bad_line_in_a_long_share_stops_the_body_at_bad(void) {
    // The longest share, its second line corrupted on the wire.
    char ssid[kDomeLinkShareSsidMax + 1];
    memset(ssid, 'S', kDomeLinkShareSsidMax);
    ssid[kDomeLinkShareSsidMax] = '\0';
    char password[kDomeLinkSharePasswordMax + 1];
    memset(password, 'P', kDomeLinkSharePasswordMax);
    password[kDomeLinkSharePasswordMax] = '\0';
    char lines[kDomeLinkShareLinesMax][kDomeLinkLineMax + 1];
    const size_t count = shareLines(ssid, password, lines);
    TEST_ASSERT_EQUAL_size_t(7, count);
    lines[1][strlen(lines[1]) - 1] = 'z';

    unsigned drops = 0;
    bool complete = false;
    for (size_t i = 0; i < count; i++) {
        DomeLineEffects fx = {};
        domeTakes(lines[i], &fx, kNow + (uint32_t)i * 10);
        drops += fx.shareDropped ? 1u : 0u;
        complete = complete || fx.shareComplete;
        TEST_ASSERT_TRUE(fx.wipeLine);
    }
    // Answered at the bad line, and again at the end line if the body sent
    // it: the body stops at the first, and ignores a bad outside sending
    // and sent.
    TEST_ASSERT_EQUAL_UINT(2, drops);
    TEST_ASSERT_FALSE(complete);
    TEST_ASSERT_TRUE(holdsNoValue(s_assembly));

    // The body hears the first #APWF,bad while it is still sending, and stops.
    DomeWifiShare share = {};
    domeWifiShareStart(share, kNow);
    char line[kDomeLinkLineMax + 1];
    TEST_ASSERT_GREATER_THAN(0, domeWifiShareNextLine(share, line, sizeof(line), kNow));
    TEST_ASSERT_GREATER_THAN(0, domeWifiShareNextLine(share, line, sizeof(line), kNow));
    TEST_ASSERT_EQUAL_INT((int)DomeWifiShareState::kSending, (int)share.state);
    domeWifiShareAnswer(share, false, kNow + 20);
    TEST_ASSERT_EQUAL_INT((int)DomeWifiShareState::kBad, (int)share.state);
    TEST_ASSERT_FALSE(domeWifiShareLineDue(share));
    // An ok can only answer a share whose every line went.
    domeWifiShareStart(share, kNow);
    domeWifiShareAnswer(share, true, kNow);
    TEST_ASSERT_EQUAL_INT((int)DomeWifiShareState::kSending, (int)share.state);
}

void test_a_stray_share_line_with_no_share_started_is_not_answered(void) {
    DomeLineEffects fx = {};
    const DomeLineAnswer answer = domeTakes("#PAWF,2,3,p,4142", &fx);
    TEST_ASSERT_EQUAL_INT((int)DomeResult::kBadValue, (int)answer.result);
    TEST_ASSERT_FALSE(fx.shareDropped);
    TEST_ASSERT_FALSE(fx.shareComplete);
    TEST_ASSERT_TRUE(fx.wipeLine);
}

void test_every_share_ends_in_an_answer_whatever_came_before(void) {
    char lines[kDomeLinkShareLinesMax][kDomeLinkLineMax + 1];
    const size_t count = shareLines(kStaSsid, kStaPassword, lines);
    TEST_ASSERT_EQUAL_size_t(3, count);
    DomeLineEffects fx = {};

    // A share with a wrong CRC: bad.
    domeTakes(lines[0], &fx);
    domeTakes(lines[1], &fx);
    domeTakes("#PAWF,3,3,end,00000000", &fx);
    TEST_ASSERT_TRUE(fx.shareDropped);

    // Then three shares in a row whose first line is lost: each answered bad
    // at its end line.
    for (int share = 0; share < 3; share++) {
        unsigned drops = 0;
        for (size_t i = 1; i < count; i++) {
            domeTakes(lines[i], &fx, kNow + (uint32_t)i * 10);
            drops += fx.shareDropped ? 1u : 0u;
            TEST_ASSERT_FALSE(fx.shareComplete);
        }
        TEST_ASSERT_EQUAL_UINT_MESSAGE(1, drops, "a share whose first line was lost");
        TEST_ASSERT_TRUE(holdsNoValue(s_assembly));
    }

    // Then a good share completes.
    for (size_t i = 0; i < count; i++) {
        domeTakes(lines[i], &fx);
    }
    TEST_ASSERT_TRUE(fx.shareComplete);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_the_route_starts_a_share_for_a_protor2astropixels_dome_on_the_slip_ring);
    RUN_TEST(test_the_route_refuses_without_the_dome_off_the_slip_ring_or_unprovisioned);
    RUN_TEST(test_a_station_body_shares_its_station_network);
    RUN_TEST(test_an_access_point_body_shares_the_network_it_hosts);
    RUN_TEST(test_the_lines_are_at_most_seven_of_52_characters_ending_with_the_crc_line);
    RUN_TEST(test_nothing_of_a_share_goes_over_udp);
    RUN_TEST(test_a_captured_log_of_the_whole_share_holds_neither_the_ssids_hex_nor_the_password);
    RUN_TEST(test_a_good_share_from_the_slip_ring_is_stored_and_answered_ok);
    RUN_TEST(test_an_open_network_is_shared_with_no_password);
    RUN_TEST(test_a_wrong_crc_a_gap_or_a_missing_part_is_dropped_and_stores_nothing);
    RUN_TEST(test_a_new_first_line_starts_the_share_again);
    RUN_TEST(test_pawf_from_udp_usb_or_api_cmd_is_blocked_needing_the_slip_ring);
    RUN_TEST(test_the_buffer_is_wiped_after_either_outcome_and_no_log_line_holds_the_values);
    RUN_TEST(test_no_reader_keeps_the_text_of_a_pawf_line);
    RUN_TEST(test_one_bad_line_in_a_long_share_stops_the_body_at_bad);
    RUN_TEST(test_a_stray_share_line_with_no_share_started_is_not_answered);
    RUN_TEST(test_every_share_ends_in_an_answer_whatever_came_before);
    return UNITY_END();
}
