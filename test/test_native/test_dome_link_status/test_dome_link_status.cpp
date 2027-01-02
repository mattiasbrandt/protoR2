// =============================================================================
// test/test_native/test_dome_link_status/test_dome_link_status.cpp
//
// The body's side of protoR2link, as /api/status dome_link shows it and as the
// Arbiter sends: a bare #APHB (AstroPixelsPlus) keeps today's behaviour, and
// protoR2astropixels' heartbeat fills in what the dome is and where it can be
// reached, and earns it the body's #PAID on the slip ring. The body's own link
// lines cannot be queued by anyone else.
// =============================================================================
#include <unity.h>

#include <ArduinoJson.h>
#include <string.h>

#include "api_drive.h"
#include "dome_link.h"
#include "dome_link_arbiter.h"
#include "dome_link_lines.h"
#include "dome_link_rx.h"
#include "drive_motion_test_hooks.h"  // g_test_millis
#include "marcduino_router.h"
#include "marcduino_test_hooks.h"  // the dome link stub: connected, tx calls, last tx
#include "robot_state.h"
#include "status_json.h"
#include "web_request_test_backend.h"

namespace {

constexpr uint32_t kNow = 100000;
constexpr uint32_t kBodyIp = (10u << 24) | 20u;

DomePeer s_peer;
DomeWifiShare s_share;

void fromDome(const char* line, uint32_t nowMs = kNow) {
    DomeLinkRx rx = {};
    rx.peer = &s_peer;
    rx.share = &s_share;
    rx.source = DomePeerSource::kUart;
    rx.nowMs = nowMs;
    bool heartbeat = false;
    TEST_ASSERT_TRUE(domeLinkRxLine(rx, line, &heartbeat));
    TEST_ASSERT_TRUE(heartbeat);
}

StatusJsonInputs statusInputs(uint32_t nowMs = kNow) {
    StatusJsonInputs in = {};
    in.uptimeMs = nowMs;
    in.firmwareVersion = "v1.12.0";
    in.fsVersion = "v1.12.0";
    in.resetReason = "poweron";
    in.sound.driver = "none";
    in.enableS3DomeCtrl = true;
    in.domeActiveTransport = DOME_LINK_TRANSPORT_UART;
    in.domeUartOwner = DOME_UART_DOME;
    in.domeHbRx = robotState.domeHbRx;
    in.domeLastSeenMs = robotState.domeLastSeenMs;
    domePeerViewOf(s_peer, nowMs, &in.domePeer);
    domeWifiShareViewOf(s_share, nowMs, &in.domeWifiShare);
    return in;
}

void statusDoc(JsonDocument& doc, uint32_t nowMs = kNow) {
    static char body[STATUS_JSON_BUFFER_BYTES];
    TEST_ASSERT_TRUE(formatStatusJson(body, sizeof(body), statusInputs(nowMs)));
    TEST_ASSERT_TRUE(deserializeJson(doc, body) == DeserializationError::Ok);
}

// One pass of the Arbiter on the slip ring, with what the dome peer says.
bool paidQueued(DomeLinkArbiterState& s, uint32_t nowMs, bool onWifi = false) {
    DomeLinkArbiterInputs in = {};
    in.nowMs = nowMs;
    in.uartHeartbeatSeen = !onWifi;
    in.staConnected = onWifi;
    in.peerKnown = onWifi;
    in.domeConnected = true;
    in.bodyIp = kBodyIp;
    in.domeTakesPaId = domePeerTakesLine(s_peer, DomePeerLine::kPaId, nowMs);
    DomePeerView view = {};
    domePeerViewOf(s_peer, nowMs, &view);
    in.domeIp = view.address;
    const DomeLinkArbiterActions a = domeLinkArbiterStep(s, in);
    for (uint8_t i = 0; i < a.sendCount; i++) {
        if (a.sends[i] == DomeLinkSend::kPaId) {
            TEST_ASSERT_TRUE(a.sendPaId);
            return true;
        }
    }
    TEST_ASSERT_FALSE(a.sendPaId);
    return false;
}

const char* const kExistingKeys[] = {"state",     "transport", "detail",     "hb_tx",      "hb_rx",
                                     "rx_overflow", "rx_unknown", "last_rx_ms", "uart_owner", "uart_owned_by_dome"};

}  // namespace

void setUp(void) {
    robotState = RobotState{};
    s_peer = DomePeer{};
    s_share = DomeWifiShare{};
    g_test_millis = kNow;
    g_test_dome_tx_ok = true;
    g_test_dome_connected = true;
    g_test_dome_tx_calls = 0;
    g_test_dome_last_tx[0] = '\0';
}

void tearDown(void) {
}

// --- AstroPixelsPlus: today's behaviour ----------------------------------------

void test_a_bare_heartbeat_is_counted_and_dome_link_keeps_its_fields(void) {
    fromDome("#APHB");
    TEST_ASSERT_EQUAL_UINT32(1, robotState.domeHbRx);
    TEST_ASSERT_EQUAL_UINT32(kNow, robotState.domeLastSeenMs);

    JsonDocument doc;
    statusDoc(doc);
    JsonObject link = doc["dome_link"];
    for (const char* key : kExistingKeys) {
        TEST_ASSERT_FALSE_MESSAGE(link[key].isNull(), key);
    }
    TEST_ASSERT_EQUAL_STRING("connected", link["state"]);
    TEST_ASSERT_EQUAL_UINT32(1, link["hb_rx"].as<uint32_t>());
    TEST_ASSERT_EQUAL_STRING("unknown", link["firmware"]);
    TEST_ASSERT_FALSE(link["serves_sections"].as<bool>());
    TEST_ASSERT_EQUAL_STRING("", link["address"]);
    TEST_ASSERT_EQUAL_STRING("idle", link["wifiShare"]);
}

void test_a_bare_heartbeat_gets_no_paid(void) {
    DomeLinkArbiterState s = {};
    for (uint32_t t = 0; t < 180000; t += 1000) {
        fromDome("#APHB", kNow + t);
        TEST_ASSERT_FALSE(paidQueued(s, kNow + t));
    }
}

void test_no_heartbeat_yet_leaves_firmware_out(void) {
    JsonDocument doc;
    statusDoc(doc);
    JsonObject link = doc["dome_link"];
    TEST_ASSERT_EQUAL_STRING("not_seen", link["state"]);
    TEST_ASSERT_TRUE(link["firmware"].isNull());
    TEST_ASSERT_FALSE(link["serves_sections"].as<bool>());
}

// --- protoR2astropixels ----------------------------------------------------------

void test_the_protor2astropixels_heartbeat_fills_in_dome_link(void) {
    fromDome("#APHB,fw=p2a,v=1.12.0,w=ok,ip=10.0.0.30,later=1");
    TEST_ASSERT_EQUAL_UINT32(1, robotState.domeHbRx);

    JsonDocument doc;
    statusDoc(doc, kNow + 250);
    JsonObject link = doc["dome_link"];
    for (const char* key : kExistingKeys) {
        TEST_ASSERT_FALSE_MESSAGE(link[key].isNull(), key);
    }
    TEST_ASSERT_EQUAL_STRING("protor2astropixels", link["firmware"]);
    TEST_ASSERT_TRUE(link["serves_sections"].as<bool>());
    TEST_ASSERT_EQUAL_STRING("1.12.0", link["version"]);
    TEST_ASSERT_EQUAL_STRING("ok", link["wifi"]);
    TEST_ASSERT_EQUAL_STRING("10.0.0.30", link["address"]);
    TEST_ASSERT_EQUAL_UINT32(250, link["address_age_ms"].as<uint32_t>());
    // The unknown key went nowhere.
    TEST_ASSERT_TRUE(link["later"].isNull());
}

void test_paid_is_queued_at_once_then_once_a_minute_on_the_slip_ring(void) {
    DomeLinkArbiterState s = {};
    fromDome("#APHB,fw=p2a,v=1.12.0,w=ok,ip=10.0.0.30");
    TEST_ASSERT_TRUE(paidQueued(s, kNow));
    uint32_t sent = 1;
    for (uint32_t t = 1000; t <= 120000; t += 1000) {
        fromDome("#APHB,fw=p2a,v=1.12.0,w=ok,ip=10.0.0.30", kNow + t);
        if (paidQueued(s, kNow + t)) {
            TEST_ASSERT_EQUAL_UINT32(0, t % kDomeLinkPaIdIntervalMs);
            sent++;
        }
    }
    TEST_ASSERT_EQUAL_UINT32(3, sent);

    // The line itself, as the link task writes it.
    DomeLinkPaId id = {};
    id.ip = kBodyIp;
    strcpy(id.host, "artoo");
    char line[kDomeLinkLineMax + 1];
    TEST_ASSERT_GREATER_THAN(0, domeLinkWritePaId(line, sizeof(line), id));
    TEST_ASSERT_EQUAL_STRING("#PAID,ip=10.0.0.20,host=artoo", line);
}

void test_paid_is_never_queued_on_wifi(void) {
    DomeLinkArbiterState s = {};
    for (uint32_t t = 6000; t < 200000; t += 1000) {
        // On a WiFi-only droid, a heartbeat from the peer the body found.
        DomeLinkRx rx = {};
        rx.peer = &s_peer;
        rx.source = DomePeerSource::kUdp;
        rx.senderIp = (10u << 24) | 30u;
        rx.foundPeerIp = rx.senderIp;
        rx.nowMs = t;
        bool heartbeat = false;
        domeLinkRxLine(rx, "#APHB,fw=p2a,v=1.12.0,w=ok,ip=10.0.0.30", &heartbeat);
        // Facts by UDP never earn a slip-ring line, nor does the route.
        TEST_ASSERT_FALSE(domePeerTakesLine(s_peer, DomePeerLine::kPaId, t));
        TEST_ASSERT_TRUE(domePeerServesSections(s_peer, t));
        TEST_ASSERT_FALSE(paidQueued(s, t, /*onWifi=*/true));
    }
}

void test_dome_link_fits_its_buffer_at_the_longest_values(void) {
    DomePeerView peer = {};
    peer.seen = true;
    peer.firmware = "protor2astropixels";
    peer.servesSections = false;
    memset(peer.version, '9', kDomeLinkVersionMax);
    peer.wifi = DomeLinkWifi::kNoIp;
    peer.addressKnown = true;
    peer.address = 0xFFFFFFFFu;
    peer.addressAgeMs = UINT32_MAX;
    DomeWifiShareView share = {};
    share.word = "idle";
    share.hasAge = true;
    share.ageMs = UINT32_MAX;
    char out[STATUS_JSON_DOME_PEER_MAX];
    const size_t written = formatDomePeerStatus(out, sizeof(out), peer, share);
    TEST_ASSERT_GREATER_THAN(0, written);
    TEST_ASSERT_LESS_THAN(sizeof(out), written);

    // The whole document with every existing dome_link value at its widest too.
    robotState.domeHbRx = UINT32_MAX;
    StatusJsonInputs in = statusInputs();
    in.domeHbRx = UINT32_MAX;
    in.bodyHbTx = UINT32_MAX;
    in.domeRxOverflowCount = UINT32_MAX;
    in.domeRxUnknownCount = UINT32_MAX;
    in.domeLastSeenMs = 1;
    in.domePeer = peer;
    in.domeWifiShare = share;
    static char body[STATUS_JSON_BUFFER_BYTES];
    TEST_ASSERT_TRUE(formatStatusJson(body, sizeof(body), in));
    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, body) == DeserializationError::Ok);
    TEST_ASSERT_EQUAL_STRING("255.255.255.255", doc["dome_link"]["address"]);
    TEST_ASSERT_EQUAL_size_t(kDomeLinkVersionMax, strlen(doc["dome_link"]["version"]));
}

// --- The body's own link lines ---------------------------------------------------

void test_nobody_else_can_queue_the_bodys_link_lines(void) {
    const char* const refused[] = {"#PAID,ip=10.0.0.99,host=laptop", "#PAWF,1,2,s,4142", "#PAHB", "#PAHB,x=1",
                                   ":OP01\r#PAID,ip=10.0.0.99", ":OP01\n#PAID,ip=10.0.0.99", ":CL00\x01"};
    for (const char* line : refused) {
        TEST_ASSERT_FALSE_MESSAGE(domeQueueTx(line), line);
        TEST_ASSERT_FALSE_MESSAGE(domeQueueTxFromCoordinator(line), line);
    }
    TEST_ASSERT_EQUAL_UINT(0, g_test_dome_tx_calls);

    // Every other line goes out as today.
    TEST_ASSERT_TRUE(domeQueueTx(":OP01"));
    TEST_ASSERT_TRUE(domeQueueTxFromCoordinator(":CL00"));
    TEST_ASSERT_TRUE(domeQueueTx("#PASL"));
    TEST_ASSERT_EQUAL_UINT(3, g_test_dome_tx_calls);
}

void test_post_api_dome_cmd_answers_a_link_line_400_and_sends_nothing(void) {
    const char* const refused[] = {"#PAID,ip=10.0.0.99,host=laptop", "#PAWF,1,2,s,4142", "#PAHB",
                                   ":OP01\r#PAID,ip=10.0.0.99", "\xFF#PAID,ip=10.0.0.99,host=laptop"};
    for (const char* line : refused) {
        const WebRequestTestParam params[] = {{"cmd", line}};
        WebRequestTestBackend backend;
        backend.params = params;
        backend.paramCount = 1;
        WebRequest req(&backend);
        handleDomeCmdPost(req);
        TEST_ASSERT_EQUAL_INT_MESSAGE(400, backend.sentCode, line);
    }
    TEST_ASSERT_EQUAL_UINT(0, g_test_dome_tx_calls);

    const WebRequestTestParam params[] = {{"cmd", ":OP01"}};
    WebRequestTestBackend backend;
    backend.params = params;
    backend.paramCount = 1;
    WebRequest req(&backend);
    handleDomeCmdPost(req);
    TEST_ASSERT_EQUAL_INT(200, backend.sentCode);
    TEST_ASSERT_EQUAL_STRING(":OP01", g_test_dome_last_tx);
}

void test_the_forward_to_the_dome_does_not_carry_a_link_line(void) {
    TEST_ASSERT_EQUAL_INT((int)MarcduinoRouteOutcome::NotRun, (int)marcduinoForwardToDome("#PAID,ip=10.0.0.99"));
    TEST_ASSERT_EQUAL_INT((int)MarcduinoRouteOutcome::NotRun, (int)marcduinoForwardToDome("#PAWF,1,2,s,4142"));
    TEST_ASSERT_EQUAL_UINT(0, g_test_dome_tx_calls);
    TEST_ASSERT_EQUAL_INT((int)MarcduinoRouteOutcome::Forwarded, (int)marcduinoForwardToDome("@0T1"));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_a_bare_heartbeat_is_counted_and_dome_link_keeps_its_fields);
    RUN_TEST(test_a_bare_heartbeat_gets_no_paid);
    RUN_TEST(test_no_heartbeat_yet_leaves_firmware_out);
    RUN_TEST(test_the_protor2astropixels_heartbeat_fills_in_dome_link);
    RUN_TEST(test_paid_is_queued_at_once_then_once_a_minute_on_the_slip_ring);
    RUN_TEST(test_paid_is_never_queued_on_wifi);
    RUN_TEST(test_dome_link_fits_its_buffer_at_the_longest_values);
    RUN_TEST(test_nobody_else_can_queue_the_bodys_link_lines);
    RUN_TEST(test_post_api_dome_cmd_answers_a_link_line_400_and_sends_nothing);
    RUN_TEST(test_the_forward_to_the_dome_does_not_carry_a_link_line);
    return UNITY_END();
}
