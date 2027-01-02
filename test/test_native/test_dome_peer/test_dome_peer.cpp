// =============================================================================
// test/test_native/test_dome_peer/test_dome_peer.cpp
//
// What the body knows of the dome (include/dome_peer.h): the one body reader
// of the heartbeat's fw. Callers ask what the dome can do, never which product
// it is, and only the dome can fill in the dome's facts.
// =============================================================================
#include <unity.h>

#include <string.h>

#include "dome_peer.h"

namespace {

constexpr uint32_t kDomeIp = (10u << 24) | 30u;        // 10.0.0.30
constexpr uint32_t kFoundIp = (10u << 24) | 31u;       // the address the body found or was given
constexpr uint32_t kStrangerIp = (10u << 24) | 99u;    // another host on the LAN

const char kP2aHeartbeat[] = "#APHB,fw=p2a,v=1.12.0,w=ok,ip=10.0.0.30";

const DomePeerLine kEveryLine[] = {DomePeerLine::kPaId, DomePeerLine::kWifiShare};

}  // namespace

void setUp(void) {
}

void tearDown(void) {
}

void test_a_bare_heartbeat_takes_no_new_line(void) {
    DomePeer peer = {};
    TEST_ASSERT_TRUE(domePeerHeartbeat(peer, "#APHB", DomePeerSource::kUart, 0, 0, 1000));
    for (DomePeerLine kind : kEveryLine) {
        TEST_ASSERT_FALSE(domePeerTakesLine(peer, kind, 1000));
    }
    TEST_ASSERT_FALSE(domePeerServesSections(peer, 1000));
    DomePeerView view = {};
    domePeerViewOf(peer, 1000, &view);
    TEST_ASSERT_TRUE(view.seen);
    TEST_ASSERT_EQUAL_STRING("unknown", view.firmware);
    TEST_ASSERT_EQUAL_UINT32(0, view.address);
}

void test_the_protor2astropixels_heartbeat_takes_the_new_lines(void) {
    DomePeer peer = {};
    TEST_ASSERT_TRUE(domePeerHeartbeat(peer, kP2aHeartbeat, DomePeerSource::kUart, 0, 0, 1000));
    for (DomePeerLine kind : kEveryLine) {
        TEST_ASSERT_TRUE(domePeerTakesLine(peer, kind, 1000));
    }
    TEST_ASSERT_TRUE(domePeerServesSections(peer, 1000));

    // A later bare heartbeat - AstroPixelsPlus back in the dome - takes them
    // away again at once.
    TEST_ASSERT_TRUE(domePeerHeartbeat(peer, "#APHB", DomePeerSource::kUart, 0, 0, 1500));
    for (DomePeerLine kind : kEveryLine) {
        TEST_ASSERT_FALSE(domePeerTakesLine(peer, kind, 1500));
    }
    TEST_ASSERT_FALSE(domePeerServesSections(peer, 1500));
}

void test_the_facts_are_kept_with_the_address_and_its_age(void) {
    DomePeer peer = {};
    domePeerHeartbeat(peer, "#APHB,fw=p2a,v=1.12.0,w=auth,ip=10.0.0.30", DomePeerSource::kUart, 0, 0, 1000);
    DomePeerView view = {};
    domePeerViewOf(peer, 1750, &view);
    TEST_ASSERT_TRUE(view.seen);
    TEST_ASSERT_EQUAL_STRING("protor2astropixels", view.firmware);
    TEST_ASSERT_TRUE(view.servesSections);
    TEST_ASSERT_EQUAL_STRING("1.12.0", view.version);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeLinkWifi::kAuth, (uint8_t)view.wifi);
    TEST_ASSERT_EQUAL_UINT32(kDomeIp, view.address);
    TEST_ASSERT_TRUE(view.addressKnown);
    TEST_ASSERT_EQUAL_UINT32(750, view.addressAgeMs);

    // A heartbeat with no address: the dome has none now.
    domePeerHeartbeat(peer, "#APHB,fw=p2a,v=1.12.0,w=nf", DomePeerSource::kUart, 0, 0, 2000);
    domePeerViewOf(peer, 2000, &view);
    TEST_ASSERT_EQUAL_UINT32(0, view.address);
    TEST_ASSERT_FALSE(view.addressKnown);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeLinkWifi::kNotFound, (uint8_t)view.wifi);
}

void test_a_version_json_or_the_log_could_not_carry_is_not_kept(void) {
    DomePeer peer = {};
    domePeerHeartbeat(peer, "#APHB,fw=p2a,v=1.\"2\\,w=ok", DomePeerSource::kUart, 0, 0, 1000);
    DomePeerView view = {};
    domePeerViewOf(peer, 1000, &view);
    TEST_ASSERT_EQUAL_STRING("", view.version);
    TEST_ASSERT_TRUE(view.servesSections);
}

void test_freshness_ends_5000_ms_after_the_last_heartbeat(void) {
    DomePeer peer = {};
    domePeerHeartbeat(peer, kP2aHeartbeat, DomePeerSource::kUart, 0, 0, 1000);
    TEST_ASSERT_TRUE(domePeerFresh(peer, 5999));
    TEST_ASSERT_TRUE(domePeerTakesLine(peer, DomePeerLine::kPaId, 5999));
    TEST_ASSERT_FALSE(domePeerFresh(peer, 6000));
    for (DomePeerLine kind : kEveryLine) {
        TEST_ASSERT_FALSE(domePeerTakesLine(peer, kind, 6000));
    }
    TEST_ASSERT_FALSE(domePeerServesSections(peer, 6000));
    // What it last said is still shown.
    DomePeerView view = {};
    domePeerViewOf(peer, 6000, &view);
    TEST_ASSERT_EQUAL_STRING("protor2astropixels", view.firmware);
    TEST_ASSERT_FALSE(view.servesSections);
}

void test_nothing_is_known_before_a_heartbeat(void) {
    DomePeer peer = {};
    DomePeerView view = {};
    domePeerViewOf(peer, 1000, &view);
    TEST_ASSERT_FALSE(view.seen);
    TEST_ASSERT_NULL(view.firmware);
    for (DomePeerLine kind : kEveryLine) {
        TEST_ASSERT_FALSE(domePeerTakesLine(peer, kind, 1000));
    }
}

void test_once_the_slip_ring_spoke_a_udp_heartbeat_changes_no_fact(void) {
    DomePeer peer = {};
    domePeerHeartbeat(peer, kP2aHeartbeat, DomePeerSource::kUart, 0, 0, 1000);
    // From a stranger, and from the found peer itself: neither is heard.
    TEST_ASSERT_FALSE(domePeerHeartbeat(peer, "#APHB", DomePeerSource::kUdp, kStrangerIp, kFoundIp, 1200));
    TEST_ASSERT_FALSE(
        domePeerHeartbeat(peer, "#APHB,fw=x,v=9,w=auth,ip=10.0.0.99", DomePeerSource::kUdp, kFoundIp, kFoundIp, 1300));
    DomePeerView view = {};
    domePeerViewOf(peer, 1300, &view);
    TEST_ASSERT_EQUAL_STRING("protor2astropixels", view.firmware);
    TEST_ASSERT_EQUAL_STRING("1.12.0", view.version);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeLinkWifi::kOk, (uint8_t)view.wifi);
    TEST_ASSERT_EQUAL_UINT32(kDomeIp, view.address);
    TEST_ASSERT_TRUE(domePeerTakesLine(peer, DomePeerLine::kPaId, 1300));

    // Nor after the slip ring went quiet: a UDP heartbeat does not keep the
    // facts fresh either.
    TEST_ASSERT_FALSE(domePeerHeartbeat(peer, kP2aHeartbeat, DomePeerSource::kUdp, kFoundIp, kFoundIp, 5500));
    TEST_ASSERT_FALSE(domePeerFresh(peer, 6000));
}

void test_on_wifi_only_facts_come_only_from_the_peer_the_body_found(void) {
    DomePeer peer = {};
    // A stranger, and a sender while no peer is found: refused.
    TEST_ASSERT_FALSE(domePeerHeartbeat(peer, kP2aHeartbeat, DomePeerSource::kUdp, kStrangerIp, kFoundIp, 1000));
    TEST_ASSERT_FALSE(domePeerHeartbeat(peer, kP2aHeartbeat, DomePeerSource::kUdp, kFoundIp, 0, 1000));
    TEST_ASSERT_FALSE(domePeerHeartbeat(peer, kP2aHeartbeat, DomePeerSource::kUdp, 0, 0, 1000));
    DomePeerView view = {};
    domePeerViewOf(peer, 1000, &view);
    TEST_ASSERT_FALSE(view.seen);

    // The found peer: taken, and the address published is the one the body
    // found, not the one the line names.
    TEST_ASSERT_TRUE(domePeerHeartbeat(peer, kP2aHeartbeat, DomePeerSource::kUdp, kFoundIp, kFoundIp, 1100));
    domePeerViewOf(peer, 1100, &view);
    TEST_ASSERT_TRUE(view.seen);
    TEST_ASSERT_EQUAL_STRING("protor2astropixels", view.firmware);
    TEST_ASSERT_EQUAL_UINT32(kFoundIp, view.address);
    TEST_ASSERT_TRUE(domePeerServesSections(peer, 1100));
}

void test_slip_ring_lines_are_taken_only_on_facts_from_the_slip_ring(void) {
    // A WiFi-only droid: fresh facts from the found peer serve sections, but
    // #PAID and the share go only on the slip ring, where no dome has spoken.
    DomePeer peer = {};
    TEST_ASSERT_TRUE(domePeerHeartbeat(peer, kP2aHeartbeat, DomePeerSource::kUdp, kFoundIp, kFoundIp, 1000));
    TEST_ASSERT_TRUE(domePeerServesSections(peer, 1000));
    for (DomePeerLine kind : kEveryLine) {
        TEST_ASSERT_FALSE(domePeerTakesLine(peer, kind, 1000));
    }
    // Once the slip ring speaks, they are taken.
    TEST_ASSERT_TRUE(domePeerHeartbeat(peer, kP2aHeartbeat, DomePeerSource::kUart, 0, 0, 1100));
    for (DomePeerLine kind : kEveryLine) {
        TEST_ASSERT_TRUE(domePeerTakesLine(peer, kind, 1100));
    }
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_a_bare_heartbeat_takes_no_new_line);
    RUN_TEST(test_the_protor2astropixels_heartbeat_takes_the_new_lines);
    RUN_TEST(test_the_facts_are_kept_with_the_address_and_its_age);
    RUN_TEST(test_a_version_json_or_the_log_could_not_carry_is_not_kept);
    RUN_TEST(test_freshness_ends_5000_ms_after_the_last_heartbeat);
    RUN_TEST(test_nothing_is_known_before_a_heartbeat);
    RUN_TEST(test_once_the_slip_ring_spoke_a_udp_heartbeat_changes_no_fact);
    RUN_TEST(test_on_wifi_only_facts_come_only_from_the_peer_the_body_found);
    RUN_TEST(test_slip_ring_lines_are_taken_only_on_facts_from_the_slip_ring);
    return UNITY_END();
}
