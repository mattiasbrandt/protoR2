// =============================================================================
// test/test_native/test_dome_body_link/test_dome_body_link.cpp
//
// The dome's side of protoR2link, pure (astropixels/src/link/):
//
//   - the link step (link_rules.h) as timelines: the serial answer to #PAHB,
//     the heartbeat's fields, the shown transport, the UDP peer's order, and
//     that losing the link changes nothing else;
//   - "from the linked body" (domeLineFromBody()): earned only through the slip
//     ring, never taken from the line;
//   - the line table (line_table.h) and its #PAHB and #PAID rows;
//   - POST /api/cmd (cmd_route.h): always status 200, in the shared answer;
//   - domeLinkSend()'s lines: one a pass on the shown transport, dropped and
//     counted while the link is down.
// =============================================================================
#include <unity.h>

#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

#include "../../../astropixels/src/link/cmd_route.h"
#include "../../../astropixels/src/link/line_table.h"
#include "../../../astropixels/src/link/link_rules.h"
#include "web_request.h"
#include "web_request_test_backend.h"

namespace {

const uint32_t kOwnIp = domeIpPack(10, 0, 0, 30);
const uint32_t kBodyIp = domeIpPack(10, 0, 0, 20);
const uint32_t kManualIp = domeIpPack(10, 0, 0, 21);
const uint32_t kSenderIp = domeIpPack(10, 0, 0, 22);
const uint32_t kMdnsIp = domeIpPack(10, 0, 0, 23);
const uint32_t kLaptopIp = domeIpPack(10, 0, 0, 99);

// A droid with its WiFi up and nothing heard yet.
DomeBodyLinkInputs quiet(uint32_t nowMs) {
    DomeBodyLinkInputs in = {};
    in.nowMs = nowMs;
    in.wifiUp = true;
    in.lookupAllowed = true;
    return in;
}

DomeBodyLinkInputs serialHb(uint32_t nowMs) {
    DomeBodyLinkInputs in = quiet(nowMs);
    in.serialHbSeen = true;
    return in;
}

DomeBodyLinkInputs udpHb(uint32_t nowMs, uint32_t sender) {
    DomeBodyLinkInputs in = quiet(nowMs);
    in.udpHbSeen = true;
    in.udpSenderIp = sender;
    return in;
}

// The time of every serial heartbeat a run of 10 ms passes sends, given the
// serial #PAHB times, from..to inclusive.
size_t serialSends(DomeBodyLinkState& s, uint32_t from, uint32_t to, const uint32_t* bodyHbs, size_t bodyHbCount,
                   uint32_t* out, size_t outMax) {
    size_t n = 0;
    for (uint32_t t = from; t <= to; t += 10) {
        bool hb = false;
        for (size_t i = 0; i < bodyHbCount; i++) {
            hb = hb || bodyHbs[i] == t;
        }
        const DomeBodyLinkActions a = domeBodyLinkStep(s, hb ? serialHb(t) : quiet(t));
        if (a.sendSerialHb && n < outMax) {
            out[n++] = t;
        }
    }
    return n;
}

}  // namespace

void setUp(void) {
}

void tearDown(void) {
}

// --- The link step -----------------------------------------------------------

void test_a_serial_pahb_is_answered_at_once_then_once_a_second(void) {
    DomeBodyLinkState s = {};
    // The dome has been up a while; its own once-a-second beat runs, the last
    // at 19000.
    for (uint32_t t = 0; t < 19100; t += 10) {
        domeBodyLinkStep(s, quiet(t));
    }
    // A #PAHB 500 ms after that beat: answered in the same pass, and the
    // once-a-second beat then counts from the answer.
    uint32_t sends[8];
    const uint32_t body[] = {19500};
    const size_t n = serialSends(s, 19100, 22600, body, 1, sends, 8);
    TEST_ASSERT_EQUAL_size_t(4, n);
    TEST_ASSERT_EQUAL_UINT32(19500, sends[0]);
    TEST_ASSERT_EQUAL_UINT32(20500, sends[1]);
    TEST_ASSERT_EQUAL_UINT32(21500, sends[2]);
    TEST_ASSERT_EQUAL_UINT32(22500, sends[3]);
}

void test_a_serial_heartbeat_goes_out_once_a_second_with_no_body(void) {
    DomeBodyLinkState s = {};
    uint32_t sends[8];
    const size_t n = serialSends(s, 0, 3000, nullptr, 0, sends, 8);
    TEST_ASSERT_EQUAL_size_t(4, n);
    TEST_ASSERT_EQUAL_UINT32(0, sends[0]);
    TEST_ASSERT_EQUAL_UINT32(1000, sends[1]);
    TEST_ASSERT_EQUAL_UINT32(2000, sends[2]);
    TEST_ASSERT_EQUAL_UINT32(3000, sends[3]);
}

void test_a_pahb_just_after_a_beat_is_answered_in_the_same_pass(void) {
    // The body listens only from its #PAHB on: a beat that left 30 ms before
    // it is not an answer it hears.
    DomeBodyLinkState s = {};
    uint32_t sends[8];
    const uint32_t body[] = {1030};
    const size_t n = serialSends(s, 0, 2100, body, 1, sends, 8);
    TEST_ASSERT_EQUAL_size_t(4, n);
    TEST_ASSERT_EQUAL_UINT32(0, sends[0]);
    TEST_ASSERT_EQUAL_UINT32(1000, sends[1]);
    TEST_ASSERT_EQUAL_UINT32(1030, sends[2]);
    TEST_ASSERT_EQUAL_UINT32(2030, sends[3]);
}

void test_a_run_of_pahb_never_fills_the_uart_fifo(void) {
    // A #PAHB in every pass for a second. The UART's FIFO holds 128 bytes and
    // drains at the slip ring's baud; every line is counted at its longest.
    // No write may find it too full, and the last #PAHB is still answered.
    constexpr double kFifoBytes = 128;
    constexpr double kLineBytes = kDomeLinkLineMax + 1;
    const double bytesPerMs = kBoardLaneWire_protor2link.baud / 10.0 / 1000.0;
    DomeBodyLinkState s = {};
    double queued = 0;
    uint32_t lastT = 0;
    uint32_t lastSend = 0;
    size_t sends = 0;
    for (uint32_t t = 5000; t <= 7000; t += 10) {
        queued -= (t - lastT) * bytesPerMs;
        queued = queued < 0 ? 0 : queued;
        lastT = t;
        const bool body = t <= 6000;
        if (domeBodyLinkStep(s, body ? serialHb(t) : quiet(t)).sendSerialHb) {
            TEST_ASSERT_LESS_OR_EQUAL_MESSAGE(kFifoBytes, queued + kLineBytes, "a write would wait");
            queued += kLineBytes;
            if (t <= 6000 + kDomeSerialLineMs) {
                lastSend = t;
                sends++;
            }
        }
    }
    // About one line per line time, never a flood: over the run and the one
    // line time after it, two lines at once and then one per line time.
    TEST_ASSERT_LESS_OR_EQUAL_size_t(2 + (1000 + kDomeSerialLineMs) / kDomeSerialLineMs, sends);
    // The #PAHB at 6000 is answered, within one line time of it.
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(6000, lastSend);
    TEST_ASSERT_LESS_OR_EQUAL_UINT32(6000 + kDomeSerialLineMs, lastSend);
}

void test_the_heartbeat_carries_its_fields_in_order(void) {
    char line[kDomeLinkLineMax + 1];
    TEST_ASSERT_GREATER_THAN(0, domeBodyLinkHeartbeat(line, sizeof(line), "1.12.0", DomeWifiPosture::kStation,
                                                      DomeWifiError::kNone, kOwnIp));
    TEST_ASSERT_EQUAL_STRING("#APHB,fw=p2a,v=1.12.0,w=ok,ip=10.0.0.30", line);
    // No address: ip left out.
    TEST_ASSERT_GREATER_THAN(0, domeBodyLinkHeartbeat(line, sizeof(line), "1.12.0", DomeWifiPosture::kStation,
                                                      DomeWifiError::kNotFound, 0));
    TEST_ASSERT_EQUAL_STRING("#APHB,fw=p2a,v=1.12.0,w=nf", line);
}

void test_the_longest_heartbeat_is_at_most_63_characters(void) {
    char version[48];
    memset(version, '7', sizeof(version) - 1);
    version[sizeof(version) - 1] = '\0';
    size_t longest = 0;
    const DomeWifiError errors[] = {DomeWifiError::kNone,      DomeWifiError::kWrongPassword,
                                    DomeWifiError::kNotFound,  DomeWifiError::kNoAddress,
                                    DomeWifiError::kNotStarted, DomeWifiError::kOther};
    const DomeWifiPosture postures[] = {DomeWifiPosture::kStation, DomeWifiPosture::kAccessPoint,
                                        DomeWifiPosture::kRecovery};
    for (DomeWifiPosture posture : postures) {
        for (DomeWifiError error : errors) {
            char line[kDomeLinkLineMax + 1];
            const size_t n = domeBodyLinkHeartbeat(line, sizeof(line), version, posture, error,
                                                   domeIpPack(255, 255, 255, 255));
            TEST_ASSERT_GREATER_THAN(0, n);
            longest = n > longest ? n : longest;
        }
    }
    TEST_ASSERT_LESS_OR_EQUAL_size_t(kDomeLinkLineMax, longest);
}

void test_w_follows_last_error_and_the_hosting_postures(void) {
    struct Row {
        DomeWifiPosture posture;
        DomeWifiError error;
        DomeLinkWifi word;
    };
    const Row rows[] = {
        {DomeWifiPosture::kStation, DomeWifiError::kNone, DomeLinkWifi::kOk},
        {DomeWifiPosture::kStation, DomeWifiError::kWrongPassword, DomeLinkWifi::kAuth},
        {DomeWifiPosture::kStation, DomeWifiError::kNotFound, DomeLinkWifi::kNotFound},
        {DomeWifiPosture::kStation, DomeWifiError::kNoAddress, DomeLinkWifi::kNoIp},
        {DomeWifiPosture::kStation, DomeWifiError::kNotStarted, DomeLinkWifi::kErr},
        {DomeWifiPosture::kStation, DomeWifiError::kOther, DomeLinkWifi::kErr},
        // Hosting: the posture, whatever the station's last error was.
        {DomeWifiPosture::kAccessPoint, DomeWifiError::kNone, DomeLinkWifi::kAp},
        {DomeWifiPosture::kAccessPoint, DomeWifiError::kWrongPassword, DomeLinkWifi::kAp},
        {DomeWifiPosture::kRecovery, DomeWifiError::kNone, DomeLinkWifi::kRecovery},
        {DomeWifiPosture::kRecovery, DomeWifiError::kNotFound, DomeLinkWifi::kRecovery},
    };
    for (const Row& row : rows) {
        TEST_ASSERT_EQUAL_UINT8((uint8_t)row.word, (uint8_t)domeLinkWifiWordOf(row.posture, row.error));
    }
    // And on the line itself.
    char line[kDomeLinkLineMax + 1];
    domeBodyLinkHeartbeat(line, sizeof(line), "1", DomeWifiPosture::kStation, DomeWifiError::kWrongPassword, 0);
    TEST_ASSERT_EQUAL_STRING("#APHB,fw=p2a,v=1,w=auth", line);
    domeBodyLinkHeartbeat(line, sizeof(line), "1", DomeWifiPosture::kStation, DomeWifiError::kNoAddress, 0);
    TEST_ASSERT_EQUAL_STRING("#APHB,fw=p2a,v=1,w=noip", line);
    domeBodyLinkHeartbeat(line, sizeof(line), "1", DomeWifiPosture::kRecovery, DomeWifiError::kNone, kOwnIp);
    TEST_ASSERT_EQUAL_STRING("#APHB,fw=p2a,v=1,w=rec,ip=10.0.0.30", line);
}

void test_uart_then_disconnected_5000_ms_after_the_last_serial_pahb(void) {
    DomeBodyLinkState s = {};
    TEST_ASSERT_EQUAL_UINT8(DOME_LINK_TRANSPORT_DISCONNECTED, domeBodyLinkStep(s, quiet(1000)).shown);
    TEST_ASSERT_EQUAL_UINT8(DOME_LINK_TRANSPORT_UART, domeBodyLinkStep(s, serialHb(2000)).shown);
    TEST_ASSERT_EQUAL_UINT8(DOME_LINK_TRANSPORT_UART, domeBodyLinkStep(s, quiet(6990)).shown);
    TEST_ASSERT_EQUAL_UINT8(DOME_LINK_TRANSPORT_DISCONNECTED, domeBodyLinkStep(s, quiet(7000)).shown);
}

void test_wifi_from_udp_heartbeats_and_serial_heartbeats_go_on_while_on_wifi(void) {
    DomeBodyLinkState s = {};
    DomeBodyLinkActions a = domeBodyLinkStep(s, udpHb(1000, kSenderIp));
    TEST_ASSERT_EQUAL_UINT8(DOME_LINK_TRANSPORT_WIFI, a.shown);
    TEST_ASSERT_TRUE(a.sendSerialHb);
    TEST_ASSERT_TRUE(a.sendUdpHb);
    TEST_ASSERT_EQUAL_UINT32(kSenderIp, a.udpPeerIp);

    size_t serial = 0;
    size_t udp = 0;
    for (uint32_t t = 1010; t <= 4000; t += 10) {
        a = domeBodyLinkStep(s, t % 1000 == 0 ? udpHb(t, kSenderIp) : quiet(t));
        TEST_ASSERT_EQUAL_UINT8(DOME_LINK_TRANSPORT_WIFI, a.shown);
        serial += a.sendSerialHb ? 1 : 0;
        udp += a.sendUdpHb ? 1 : 0;
    }
    TEST_ASSERT_EQUAL_size_t(3, serial);
    TEST_ASSERT_EQUAL_size_t(3, udp);

    // A serial #PAHB wins over UDP: the slip ring is the link.
    TEST_ASSERT_EQUAL_UINT8(DOME_LINK_TRANSPORT_UART, domeBodyLinkStep(s, serialHb(4010)).shown);
    // And WiFi again once the slip ring went quiet and UDP did not.
    TEST_ASSERT_EQUAL_UINT8(DOME_LINK_TRANSPORT_WIFI, domeBodyLinkStep(s, udpHb(9010, kSenderIp)).shown);
    TEST_ASSERT_EQUAL_UINT8(DOME_LINK_TRANSPORT_DISCONNECTED, domeBodyLinkStep(s, quiet(14010)).shown);
}

void test_no_udp_heartbeat_without_a_peer_or_without_wifi(void) {
    DomeBodyLinkState s = {};
    DomeBodyLinkInputs in = quiet(0);
    in.lookupAllowed = false;
    TEST_ASSERT_FALSE(domeBodyLinkStep(s, in).sendUdpHb);
    in = quiet(1000);
    in.wifiUp = false;
    in.manualBodyIp = kManualIp;
    const DomeBodyLinkActions a = domeBodyLinkStep(s, in);
    TEST_ASSERT_FALSE(a.sendUdpHb);
    TEST_ASSERT_TRUE(a.sendSerialHb);
}

void test_the_peer_order_is_manual_paid_sender_then_mdns(void) {
    DomeBodyLinkState s = {};
    DomeBodyLinkInputs in = udpHb(0, kSenderIp);
    in.mdnsAnswerIp = kMdnsIp;
    in.paidBodyIp = kBodyIp;
    in.manualBodyIp = kManualIp;
    DomeBodyLinkActions a = domeBodyLinkStep(s, in);
    TEST_ASSERT_EQUAL_UINT32(kManualIp, a.udpPeerIp);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeLinkPeerSource::kManual, (uint8_t)a.peerSource);
    TEST_ASSERT_FALSE(a.lookupDue);

    in = quiet(1000);
    in.paidBodyIp = kBodyIp;
    a = domeBodyLinkStep(s, in);
    TEST_ASSERT_EQUAL_UINT32(kBodyIp, a.udpPeerIp);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeLinkPeerSource::kPaid, (uint8_t)a.peerSource);

    a = domeBodyLinkStep(s, quiet(2000));
    TEST_ASSERT_EQUAL_UINT32(kSenderIp, a.udpPeerIp);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeLinkPeerSource::kSender, (uint8_t)a.peerSource);
    TEST_ASSERT_FALSE(a.lookupDue);

    // The mDNS answer is kept, behind the sender: losing WiFi forgets both.
    in = quiet(3000);
    in.wifiUp = false;
    a = domeBodyLinkStep(s, in);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeLinkPeerSource::kNone, (uint8_t)a.peerSource);
    TEST_ASSERT_EQUAL_UINT32(0, a.udpPeerIp);
}

void test_mdns_looks_up_artoo_and_firebeetle2_alternating_every_10000_ms_while_unknown(void) {
    DomeBodyLinkState s = {};
    const char* asked[4] = {};
    uint32_t at[4] = {};
    size_t n = 0;
    for (uint32_t t = 0; t <= 30000; t += 10) {
        const DomeBodyLinkActions a = domeBodyLinkStep(s, quiet(t));
        if (a.lookupDue && n < 4) {
            asked[n] = a.lookupName;
            at[n] = t;
            n++;
        }
    }
    TEST_ASSERT_EQUAL_size_t(4, n);
    TEST_ASSERT_EQUAL_UINT32(0, at[0]);
    TEST_ASSERT_EQUAL_UINT32(10000, at[1]);
    TEST_ASSERT_EQUAL_UINT32(20000, at[2]);
    TEST_ASSERT_EQUAL_UINT32(30000, at[3]);
    TEST_ASSERT_EQUAL_STRING("artoo", asked[0]);
    TEST_ASSERT_EQUAL_STRING("firebeetle2", asked[1]);
    TEST_ASSERT_EQUAL_STRING("artoo", asked[2]);
    TEST_ASSERT_EQUAL_STRING("firebeetle2", asked[3]);

    // An answer ends the lookups and becomes the peer.
    DomeBodyLinkInputs in = quiet(30010);
    in.mdnsAnswerIp = kMdnsIp;
    DomeBodyLinkActions a = domeBodyLinkStep(s, in);
    TEST_ASSERT_EQUAL_UINT32(kMdnsIp, a.udpPeerIp);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeLinkPeerSource::kMdns, (uint8_t)a.peerSource);
    for (uint32_t t = 30020; t <= 60000; t += 10) {
        TEST_ASSERT_FALSE(domeBodyLinkStep(s, quiet(t)).lookupDue);
    }
}

void test_no_lookup_where_mdns_cannot_run(void) {
    DomeBodyLinkState s = {};
    DomeBodyLinkInputs in = quiet(0);
    in.lookupAllowed = false;
    for (uint32_t t = 0; t <= 30000; t += 10) {
        in.nowMs = t;
        TEST_ASSERT_FALSE(domeBodyLinkStep(s, in).lookupDue);
    }
}

void test_losing_the_link_changes_nothing_else(void) {
    DomeBodyLinkState s = {};
    DomeBodyLinkInputs in = serialHb(1000);
    in.paidBodyIp = kBodyIp;
    const DomeBodyLinkActions linked = domeBodyLinkStep(s, in);
    TEST_ASSERT_EQUAL_UINT8(DOME_LINK_TRANSPORT_UART, linked.shown);

    // 5 s of silence: only the shown transport moves. The beat goes on, the
    // body's address is kept, and the actions hold nothing that acts on a part.
    in = quiet(6000);
    in.paidBodyIp = kBodyIp;
    const DomeBodyLinkActions lost = domeBodyLinkStep(s, in);
    TEST_ASSERT_EQUAL_UINT8(DOME_LINK_TRANSPORT_DISCONNECTED, lost.shown);
    TEST_ASSERT_TRUE(lost.sendSerialHb);
    TEST_ASSERT_EQUAL_UINT32(kBodyIp, lost.udpPeerIp);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeLinkPeerSource::kPaid, (uint8_t)lost.peerSource);
    TEST_ASSERT_TRUE(lost.sendUdpHb);
}

// --- From the linked body -----------------------------------------------------

void test_from_body_is_earned_only_through_the_slip_ring(void) {
    // Serial: within 5000 ms of a serial #PAHB, and never otherwise.
    TEST_ASSERT_TRUE(domeLineFromBody(DomeLineSource::kSerial, 0, true, 0, 0));
    TEST_ASSERT_FALSE(domeLineFromBody(DomeLineSource::kSerial, 0, false, kBodyIp, kManualIp));

    // UDP and /api/cmd: from the #PAID address or the manual body IP, also
    // after the slip ring went quiet.
    const DomeLineSource network[] = {DomeLineSource::kUdp, DomeLineSource::kApiCmd};
    for (DomeLineSource source : network) {
        TEST_ASSERT_TRUE(domeLineFromBody(source, kBodyIp, false, kBodyIp, 0));
        TEST_ASSERT_TRUE(domeLineFromBody(source, kManualIp, false, kBodyIp, kManualIp));
        TEST_ASSERT_TRUE(domeLineFromBody(source, kBodyIp, true, kBodyIp, kManualIp));
        // Any other sender, the last UDP sender and an mDNS answer among them.
        TEST_ASSERT_FALSE(domeLineFromBody(source, kSenderIp, true, kBodyIp, kManualIp));
        TEST_ASSERT_FALSE(domeLineFromBody(source, kMdnsIp, true, kBodyIp, kManualIp));
        // No body address known: nobody is the body.
        TEST_ASSERT_FALSE(domeLineFromBody(source, kBodyIp, true, 0, 0));
        // A sender the dome could not name.
        TEST_ASSERT_FALSE(domeLineFromBody(source, 0, true, 0, 0));
    }

    // USB: never.
    TEST_ASSERT_FALSE(domeLineFromBody(DomeLineSource::kUsb, kBodyIp, true, kBodyIp, kBodyIp));
}

void test_the_serial_flag_lasts_5000_ms_from_the_last_serial_pahb(void) {
    DomeBodyLinkState s = {};
    TEST_ASSERT_FALSE(domeBodyLinkSerialFresh(s, 0));
    domeBodyLinkStep(s, serialHb(1000));
    TEST_ASSERT_TRUE(domeBodyLinkSerialFresh(s, 1000));
    TEST_ASSERT_TRUE(domeBodyLinkSerialFresh(s, 5990));
    TEST_ASSERT_FALSE(domeBodyLinkSerialFresh(s, 6000));
    // A UDP heartbeat never makes the serial flag.
    domeBodyLinkStep(s, udpHb(7000, kBodyIp));
    TEST_ASSERT_FALSE(domeBodyLinkSerialFresh(s, 7000));
}

// --- The line table -----------------------------------------------------------

namespace {

DomeLineAnswer takeTest(const DomeLineContext&, const char*) {
    return {DomeResult::kOk, DomeWhy::kNone};
}

DomeLineAnswer submit(DomeLineSource source, bool fromBody, uint32_t sender, const char* line,
                      DomeLineEffects* effects) {
    DomeLineContext ctx = {};
    ctx.source = source;
    ctx.fromBody = fromBody;
    ctx.senderIp = sender;
    ctx.effects = effects;
    return domeLineDispatch(kDomeLineRows, kDomeLineRowCount, ctx, line);
}

}  // namespace

void test_a_registered_row_takes_its_line_and_an_unregistered_one_answers_unknown(void) {
    const DomeLineRow rows[] = {{":TEST", takeTest}};
    DomeLineEffects effects = {};
    DomeLineContext ctx = {DomeLineSource::kSerial, true, 0, &effects};
    DomeLineAnswer a = domeLineDispatch(rows, 1, ctx, ":TEST");
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeResult::kOk, (uint8_t)a.result);
    a = domeLineDispatch(rows, 1, ctx, ":TEST,1");
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeResult::kOk, (uint8_t)a.result);
    // The whole head: a longer one is not the row's.
    a = domeLineDispatch(rows, 1, ctx, ":TESTX");
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeResult::kUnknown, (uint8_t)a.result);
    a = domeLineDispatch(rows, 1, ctx, ":OP01");
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeResult::kUnknown, (uint8_t)a.result);

    // The dome's own table: the body's WiFi share has its row
    // (test_dome_wifi_share), and a line no row takes is unknown.
    TEST_ASSERT_NOT_EQUAL((uint8_t)DomeResult::kUnknown,
                          (uint8_t)submit(DomeLineSource::kSerial, true, 0, "#PAWF,1,3,s,41", &effects).result);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeResult::kUnknown,
                            (uint8_t)submit(DomeLineSource::kSerial, true, 0, ":OP01", &effects).result);
}

void test_the_pahb_row_records_the_heartbeat_of_its_entrance(void) {
    DomeLineEffects effects = {};
    DomeLineAnswer a = submit(DomeLineSource::kSerial, false, 0, "#PAHB", &effects);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeResult::kOk, (uint8_t)a.result);
    TEST_ASSERT_TRUE(effects.serialHb);
    TEST_ASSERT_FALSE(effects.udpHb);

    effects = {};
    submit(DomeLineSource::kUdp, false, kSenderIp, "#PAHB", &effects);
    TEST_ASSERT_TRUE(effects.udpHb);
    TEST_ASSERT_EQUAL_UINT32(kSenderIp, effects.udpSenderIp);
    TEST_ASSERT_FALSE(effects.serialHb);

    // USB and /api/cmd are no transport: a #PAHB there makes no link.
    effects = {};
    submit(DomeLineSource::kUsb, false, 0, "#PAHB", &effects);
    submit(DomeLineSource::kApiCmd, false, kSenderIp, "#PAHB", &effects);
    TEST_ASSERT_FALSE(effects.serialHb);
    TEST_ASSERT_FALSE(effects.udpHb);
}

void test_paid_counts_only_from_the_slip_ring_with_from_body(void) {
    DomeLineEffects effects = {};
    DomeLineAnswer a = submit(DomeLineSource::kSerial, true, 0, "#PAID,ip=10.0.0.20,host=artoo", &effects);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeResult::kOk, (uint8_t)a.result);
    TEST_ASSERT_TRUE(effects.bodyAddress);
    TEST_ASSERT_EQUAL_UINT32(kBodyIp, effects.bodyIp);
    TEST_ASSERT_EQUAL_STRING("artoo", effects.bodyHost);

    // From UDP or /api/cmd, even from the body's own address: blocked, not
    // from the body, and nothing changes, so no network sender makes itself
    // the linked body.
    const DomeLineSource network[] = {DomeLineSource::kUdp, DomeLineSource::kApiCmd, DomeLineSource::kUsb};
    for (DomeLineSource source : network) {
        effects = {};
        a = submit(source, true, kBodyIp, "#PAID,ip=10.0.0.99,host=laptop", &effects);
        TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeResult::kBlocked, (uint8_t)a.result);
        TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeWhy::kNotFromBody, (uint8_t)a.why);
        TEST_ASSERT_FALSE(effects.bodyAddress);
        effects = {};
        a = submit(source, false, kLaptopIp, "#PAID,ip=10.0.0.99,host=laptop", &effects);
        TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeResult::kBlocked, (uint8_t)a.result);
        TEST_ASSERT_FALSE(effects.bodyAddress);
    }

    // On the slip ring with no fresh #PAHB: not the body either.
    effects = {};
    a = submit(DomeLineSource::kSerial, false, 0, "#PAID,ip=10.0.0.20,host=artoo", &effects);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeResult::kBlocked, (uint8_t)a.result);
    TEST_ASSERT_FALSE(effects.bodyAddress);

    // From the body, but not a line the dome can use.
    effects = {};
    a = submit(DomeLineSource::kSerial, true, 0, "#PAID,host=artoo", &effects);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeResult::kBadValue, (uint8_t)a.result);
    TEST_ASSERT_FALSE(effects.bodyAddress);
}

void test_a_paid_by_udp_changes_neither_the_body_address_nor_the_flag(void) {
    // The body's address as the slip ring gave it, then a laptop's #PAID by UDP.
    DomeLineEffects effects = {};
    submit(DomeLineSource::kSerial, true, 0, "#PAID,ip=10.0.0.20,host=artoo", &effects);
    const uint32_t paid = effects.bodyIp;
    DomeLineEffects laptop = {};
    submit(DomeLineSource::kUdp, domeLineFromBody(DomeLineSource::kUdp, kLaptopIp, false, paid, 0), kLaptopIp,
           "#PAID,ip=10.0.0.99,host=laptop", &laptop);
    TEST_ASSERT_FALSE(laptop.bodyAddress);
    // The laptop is still not the body, the body still is.
    TEST_ASSERT_FALSE(domeLineFromBody(DomeLineSource::kUdp, kLaptopIp, false, paid, 0));
    TEST_ASSERT_TRUE(domeLineFromBody(DomeLineSource::kUdp, kBodyIp, false, paid, 0));
}

// --- POST /api/cmd --------------------------------------------------------------

namespace {

unsigned g_badLines = 0;
uint32_t g_submittedSender = 0;
bool g_submittedFromBody = false;
char g_submitted[kDomeLinkLineMax + 1];

// As the device's domeLinkSubmitFromWeb() decides it: the body's address heard
// on the slip ring is kBodyIp, the manual one kManualIp, the slip ring quiet.
DomeLineAnswer submitLine(const char* line, uint32_t sender) {
    snprintf(g_submitted, sizeof(g_submitted), "%s", line);
    g_submittedSender = sender;
    g_submittedFromBody = domeLineFromBody(DomeLineSource::kApiCmd, sender, false, kBodyIp, kManualIp);
    DomeLineEffects effects = {};
    return submit(DomeLineSource::kApiCmd, g_submittedFromBody, sender, line, &effects);
}

void badLine() {
    g_badLines++;
}

const DomeCmdPort kPort = {submitLine, badLine};

struct Answer {
    int code;
    bool ok;
    bool recognized;
    char result[16];
    char why[24];
};

Answer post(const char* cmd, uint32_t peer = kBodyIp) {
    const WebRequestTestParam params[] = {{"cmd", cmd}};
    WebRequestTestBackend backend;
    backend.params = params;
    backend.paramCount = cmd != nullptr ? 1 : 0;
    backend.isGet = false;
    backend.remoteIpV4 = peer;
    WebRequest req(&backend);
    domeCmdPost(req, kPort);
    TEST_ASSERT_EQUAL_UINT(1, backend.sendCalls);
    Answer a = {};
    a.code = backend.sentCode;
    JsonDocument doc;
    TEST_ASSERT_TRUE(deserializeJson(doc, backend.sentBody) == DeserializationError::Ok);
    a.ok = doc["ok"].as<bool>();
    a.recognized = doc["recognized"].as<bool>();
    snprintf(a.result, sizeof(a.result), "%s", doc["result"].as<const char*>());
    snprintf(a.why, sizeof(a.why), "%s", doc["why"] | "");
    return a;
}

}  // namespace

void test_api_cmd_answers_status_200_in_the_shared_shape(void) {
    g_badLines = 0;

    Answer a = post(":OP01");
    TEST_ASSERT_EQUAL_INT(200, a.code);
    TEST_ASSERT_EQUAL_STRING("unknown", a.result);
    TEST_ASSERT_FALSE(a.recognized);
    TEST_ASSERT_FALSE(a.ok);
    TEST_ASSERT_EQUAL_STRING(":OP01", g_submitted);
    TEST_ASSERT_EQUAL_UINT32(kBodyIp, g_submittedSender);

    char overlong[kDomeLinkLineMax + 2];
    memset(overlong, 'x', kDomeLinkLineMax + 1);
    overlong[kDomeLinkLineMax + 1] = '\0';
    a = post(overlong);
    TEST_ASSERT_EQUAL_INT(200, a.code);
    TEST_ASSERT_EQUAL_STRING("too long", a.result);
    TEST_ASSERT_TRUE(a.recognized);

    a = post("");
    TEST_ASSERT_EQUAL_INT(200, a.code);
    TEST_ASSERT_EQUAL_STRING("bad value", a.result);
    TEST_ASSERT_TRUE(a.recognized);

    // No field at all is an empty line too.
    a = post(nullptr);
    TEST_ASSERT_EQUAL_INT(200, a.code);
    TEST_ASSERT_EQUAL_STRING("bad value", a.result);

    // A row's refusal comes back as it is.
    a = post("#PAID,ip=10.0.0.99,host=laptop");
    TEST_ASSERT_EQUAL_INT(200, a.code);
    TEST_ASSERT_EQUAL_STRING("blocked", a.result);
    TEST_ASSERT_EQUAL_STRING("not from the body", a.why);
    TEST_ASSERT_TRUE(a.recognized);

    // Too long and empty are counted; a line the dome does not know is not a
    // bad line.
    TEST_ASSERT_EQUAL_UINT(3, g_badLines);
}

void test_api_cmd_takes_63_characters_and_the_body_trailing_cr(void) {
    char longest[kDomeLinkLineMax + 1];
    memset(longest, 'y', kDomeLinkLineMax);
    longest[kDomeLinkLineMax] = '\0';
    Answer a = post(longest);
    TEST_ASSERT_EQUAL_STRING("unknown", a.result);
    TEST_ASSERT_EQUAL_STRING(longest, g_submitted);

    // The body sends its queued lines with their CR (src/tasks/dome_link.cpp):
    // the line ends there, and 63 characters before it still fit.
    char withCr[kDomeLinkLineMax + 2];
    snprintf(withCr, sizeof(withCr), "%s\r", longest);
    a = post(withCr);
    TEST_ASSERT_EQUAL_STRING("unknown", a.result);
    TEST_ASSERT_EQUAL_STRING(longest, g_submitted);

    // One request is one line: a line end inside it is a value the dome
    // cannot use.
    a = post(":OP01\r:OP02");
    TEST_ASSERT_EQUAL_STRING("bad value", a.result);
    a = post("\r\n");
    TEST_ASSERT_EQUAL_STRING("bad value", a.result);
}

void test_api_cmd_judges_the_whole_value_never_a_cut_one(void) {
    // A valid 63-character line, then a line end and more: the value as a
    // whole is not one line.
    char value[kDomeLinkLineMax + 16];
    memset(value, 'z', kDomeLinkLineMax);
    snprintf(value + kDomeLinkLineMax, sizeof(value) - kDomeLinkLineMax, "\r\n\rmore");
    g_submitted[0] = '\0';
    Answer a = post(value);
    TEST_ASSERT_EQUAL_STRING("bad value", a.result);
    TEST_ASSERT_EQUAL_STRING("", g_submitted);
    // Far past any buffer: too long, judged by its whole length.
    char huge[300];
    memset(huge, 'h', sizeof(huge) - 1);
    huge[sizeof(huge) - 1] = '\0';
    a = post(huge);
    TEST_ASSERT_EQUAL_STRING("too long", a.result);
    TEST_ASSERT_EQUAL_STRING("", g_submitted);
}

void test_api_cmd_takes_the_sender_from_the_request(void) {
    // The #PAID address and the manual one are the body's.
    post(":OP01", kBodyIp);
    TEST_ASSERT_EQUAL_UINT32(kBodyIp, g_submittedSender);
    TEST_ASSERT_TRUE(g_submittedFromBody);
    post(":OP01", kManualIp);
    TEST_ASSERT_EQUAL_UINT32(kManualIp, g_submittedSender);
    TEST_ASSERT_TRUE(g_submittedFromBody);
    // Another host on the network is not.
    post(":OP01", kLaptopIp);
    TEST_ASSERT_EQUAL_UINT32(kLaptopIp, g_submittedSender);
    TEST_ASSERT_FALSE(g_submittedFromBody);
    // A peer the server cannot name is 0, and 0 is never the body.
    post(":OP01", 0);
    TEST_ASSERT_EQUAL_UINT32(0, g_submittedSender);
    TEST_ASSERT_FALSE(g_submittedFromBody);
    // From the body's own address, #PAID is still refused off the slip ring.
    const Answer a = post("#PAID,ip=10.0.0.99,host=laptop", kBodyIp);
    TEST_ASSERT_TRUE(g_submittedFromBody);
    TEST_ASSERT_EQUAL_STRING("blocked", a.result);
    TEST_ASSERT_EQUAL_STRING("not from the body", a.why);
}

// --- domeLinkSend(): the dome's own lines to the body ----------------------------

void test_a_dome_line_goes_on_serial_when_uart(void) {
    DomeBodyLinkState s = {};
    domeBodyLinkStep(s, serialHb(1000));  // answered in its own pass
    DomeBodyLinkInputs in = quiet(1100);
    in.queuedLine = true;
    const DomeBodyLinkActions a = domeBodyLinkStep(s, in);
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_UART, (int)a.shown);
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSendRoute::kSerial, (int)a.sendQueued);
}

void test_a_dome_line_goes_by_udp_when_wifi(void) {
    DomeBodyLinkState s = {};
    domeBodyLinkStep(s, udpHb(1000, kSenderIp));
    DomeBodyLinkInputs in = quiet(1100);
    in.queuedLine = true;
    const DomeBodyLinkActions a = domeBodyLinkStep(s, in);
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_WIFI, (int)a.shown);
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSendRoute::kUdp, (int)a.sendQueued);
    TEST_ASSERT_EQUAL_UINT32(kSenderIp, a.udpPeerIp);
}

void test_a_dome_line_is_dropped_when_disconnected(void) {
    DomeBodyLinkState s = {};
    DomeBodyLinkInputs in = quiet(1000);
    in.queuedLine = true;
    DomeBodyLinkActions a = domeBodyLinkStep(s, in);
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_DISCONNECTED, (int)a.shown);
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSendRoute::kDrop, (int)a.sendQueued);

    // And once the slip ring has gone quiet for 5000 ms.
    domeBodyLinkStep(s, serialHb(2000));
    in = quiet(7000);
    in.queuedLine = true;
    a = domeBodyLinkStep(s, in);
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_DISCONNECTED, (int)a.shown);
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSendRoute::kDrop, (int)a.sendQueued);
}

void test_a_dome_line_waits_while_the_serial_wire_is_full(void) {
    // The heartbeat goes first; a line waits for room on the wire, never
    // pushing the UART's FIFO past two lines.
    DomeBodyLinkState s = {};
    DomeBodyLinkInputs in = serialHb(1000);
    in.queuedLine = true;
    DomeBodyLinkActions a = domeBodyLinkStep(s, in);
    TEST_ASSERT_TRUE(a.sendSerialHb);
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSendRoute::kSerial, (int)a.sendQueued);
    in = quiet(1010);
    in.queuedLine = true;
    a = domeBodyLinkStep(s, in);
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSendRoute::kNone, (int)a.sendQueued);
    in = quiet(1000 + 2 * kDomeSerialLineMs);
    in.queuedLine = true;
    a = domeBodyLinkStep(s, in);
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSendRoute::kSerial, (int)a.sendQueued);
    // Nothing queued, nothing sent.
    a = domeBodyLinkStep(s, quiet(1000 + 4 * kDomeSerialLineMs));
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSendRoute::kNone, (int)a.sendQueued);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_a_serial_pahb_is_answered_at_once_then_once_a_second);
    RUN_TEST(test_a_serial_heartbeat_goes_out_once_a_second_with_no_body);
    RUN_TEST(test_a_pahb_just_after_a_beat_is_answered_in_the_same_pass);
    RUN_TEST(test_a_run_of_pahb_never_fills_the_uart_fifo);
    RUN_TEST(test_the_heartbeat_carries_its_fields_in_order);
    RUN_TEST(test_the_longest_heartbeat_is_at_most_63_characters);
    RUN_TEST(test_w_follows_last_error_and_the_hosting_postures);
    RUN_TEST(test_uart_then_disconnected_5000_ms_after_the_last_serial_pahb);
    RUN_TEST(test_wifi_from_udp_heartbeats_and_serial_heartbeats_go_on_while_on_wifi);
    RUN_TEST(test_no_udp_heartbeat_without_a_peer_or_without_wifi);
    RUN_TEST(test_the_peer_order_is_manual_paid_sender_then_mdns);
    RUN_TEST(test_mdns_looks_up_artoo_and_firebeetle2_alternating_every_10000_ms_while_unknown);
    RUN_TEST(test_no_lookup_where_mdns_cannot_run);
    RUN_TEST(test_losing_the_link_changes_nothing_else);
    RUN_TEST(test_from_body_is_earned_only_through_the_slip_ring);
    RUN_TEST(test_the_serial_flag_lasts_5000_ms_from_the_last_serial_pahb);
    RUN_TEST(test_a_registered_row_takes_its_line_and_an_unregistered_one_answers_unknown);
    RUN_TEST(test_the_pahb_row_records_the_heartbeat_of_its_entrance);
    RUN_TEST(test_paid_counts_only_from_the_slip_ring_with_from_body);
    RUN_TEST(test_a_paid_by_udp_changes_neither_the_body_address_nor_the_flag);
    RUN_TEST(test_api_cmd_answers_status_200_in_the_shared_shape);
    RUN_TEST(test_api_cmd_takes_63_characters_and_the_body_trailing_cr);
    RUN_TEST(test_api_cmd_judges_the_whole_value_never_a_cut_one);
    RUN_TEST(test_api_cmd_takes_the_sender_from_the_request);
    RUN_TEST(test_a_dome_line_goes_on_serial_when_uart);
    RUN_TEST(test_a_dome_line_goes_by_udp_when_wifi);
    RUN_TEST(test_a_dome_line_is_dropped_when_disconnected);
    RUN_TEST(test_a_dome_line_waits_while_the_serial_wire_is_full);
    return UNITY_END();
}
