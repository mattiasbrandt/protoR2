// =============================================================================
// test/test_native/test_body_dome_stop/test_body_dome_stop.cpp
//
// The body's half of a dome Stop, and the dome's own '#' lines on the body:
// #APST is the same non-latching stop as POST /api/seq/stop, and a running
// sequence ends on it; #APWF,ok and #APWF,bad give the WiFi share its outcome;
// neither is a line the body does not know (include/dome_link_rx.h). The list
// of '#' lines the body acts on matches the whole head of a line
// (include/marcduino_helpers.h).
// =============================================================================
#include <string.h>

#include <unity.h>

#include "Preferences.h"
#include "config_store.h"
#include "dome_link_rx.h"
#include "dome_wifi_share.h"
#include "drive_motion_test_hooks.h"  // g_test_millis
#include "marcduino_helpers.h"
#include "marcduino_ownership.h"
#include "marcduino_test_hooks.h"  // the dome link stub
#include "robot_state.h"
#include "seq_store_index.h"
#include "sequence_dispatcher.h"
#include "sequence_dispatcher_test_hooks.h"
#include "sequence_run_takeover.h"

namespace {

uint32_t now = 1000;

void tick(uint32_t ms = 10, const char* run = nullptr) {
    now += ms;
    g_test_millis = now;
    SequenceRequest req = {};
    if (run != nullptr) {
        strncpy(req.name, run, sizeof(req.name) - 1);
        req.src = SRC_WEB_API;
    }
    sequenceDispatcherTick(run != nullptr ? &req : nullptr, now);
}

DomePeer s_peer;
DomeWifiShare s_share;

// A line from the dome, on the slip ring unless said otherwise.
bool fromDome(const char* line, DomePeerSource source = DomePeerSource::kUart) {
    DomeLinkRx rx = {};
    rx.peer = &s_peer;
    rx.share = &s_share;
    rx.source = source;
    rx.nowMs = now;
    bool heartbeat = false;
    return domeLinkRxLine(rx, line, &heartbeat);
}

const char* shareWord() {
    DomeWifiShareView view = {};
    domeWifiShareViewOf(s_share, now, &view);
    return view.word;
}

}  // namespace

void setUp(void) {
    robotState = RobotState{};
    g_test_dome_connected = false;
    g_test_dome_tx_ok = true;
    seqStoreIndexClear();
    now += 100000;
    g_test_millis = now;
    sequenceDispatcherBegin();
    // The boot pass is a sweep; Stop ends it, so every case starts idle.
    sequenceStopRequest();
    tick();
    s_peer = DomePeer{};
    s_share = DomeWifiShare{};
}

void tearDown(void) {
}

void test_the_domes_stop_is_the_stop_post_api_seq_stop_sets(void) {
    robotState.seqStopRequested = false;
    TEST_ASSERT_TRUE(fromDome("#APST"));
    TEST_ASSERT_TRUE(robotState.seqStopRequested);
}

void test_the_domes_stop_ends_a_running_sequence_and_starts_nothing(void) {
    tick(10, "DM:VADER");
    TEST_ASSERT_TRUE_MESSAGE(sequenceDispatcherRunning() & RUN_TAKEOVER_SEQUENCE, "a sequence is running");

    TEST_ASSERT_TRUE(fromDome("#APST"));
    tick();
    TEST_ASSERT_FALSE(sequenceDispatcherRunning() & RUN_TAKEOVER_SEQUENCE);
    // It latches nothing, and the next run starts as usual.
    TEST_ASSERT_FALSE(robotState.estop);
    TEST_ASSERT_FALSE(robotState.seqStopRequested);
    tick(10, "DM:VADER");
    TEST_ASSERT_TRUE(sequenceDispatcherRunning() & RUN_TAKEOVER_SEQUENCE);
}

void test_the_share_answer_sets_the_wifi_share_outcome(void) {
    TEST_ASSERT_EQUAL_STRING("idle", shareWord());
    s_share.state = DomeWifiShareState::kSent;
    s_share.atMs = now;
    TEST_ASSERT_EQUAL_STRING("sent", shareWord());
    TEST_ASSERT_TRUE(fromDome("#APWF,ok"));
    TEST_ASSERT_EQUAL_STRING("ok", shareWord());

    s_share.state = DomeWifiShareState::kSent;
    TEST_ASSERT_TRUE(fromDome("#APWF,bad"));
    TEST_ASSERT_EQUAL_STRING("bad", shareWord());
}

void test_a_share_answer_by_udp_or_with_no_share_sent_changes_nothing(void) {
    // Taken as the dome's line, so never unknown, but only the slip ring
    // answers a share, and only one that was sent.
    TEST_ASSERT_TRUE(fromDome("#APWF,ok"));
    TEST_ASSERT_EQUAL_STRING("idle", shareWord());
    s_share.state = DomeWifiShareState::kSent;
    TEST_ASSERT_TRUE(fromDome("#APWF,ok", DomePeerSource::kUdp));
    TEST_ASSERT_EQUAL_STRING("sent", shareWord());
}

void test_neither_line_is_a_line_the_body_does_not_know(void) {
    // domeLinkRxLine() taking a line is what keeps it out of rx_unknown and
    // the whole-line debug log (src/tasks/dome_link.cpp parseDomeRxLine()).
    TEST_ASSERT_TRUE(fromDome("#APST"));
    TEST_ASSERT_TRUE(fromDome("#APST", DomePeerSource::kUdp));
    TEST_ASSERT_TRUE(fromDome("#APWF,ok"));
    TEST_ASSERT_TRUE(fromDome("#APWF,bad"));
    // A line that is not the dome's own goes on to the Marcduino parser.
    TEST_ASSERT_FALSE(fromDome(":SE01"));
    TEST_ASSERT_FALSE(fromDome("#APSTX"));
    TEST_ASSERT_FALSE(robotState.estop);
}

void test_the_body_hash_list_matches_the_whole_head(void) {
    TEST_ASSERT_TRUE(marcduino_is_body_hash_command("#APWF,ok"));
    TEST_ASSERT_TRUE(marcduino_is_body_hash_command("#APWF,bad"));
    TEST_ASSERT_TRUE(marcduino_is_body_hash_command("#APST"));
    TEST_ASSERT_TRUE(marcduino_is_body_hash_command("#APSL"));
    TEST_ASSERT_TRUE(marcduino_is_body_hash_command("#APWU"));
    TEST_ASSERT_TRUE(marcduino_is_body_hash_command("#PAHB"));
    TEST_ASSERT_FALSE(marcduino_is_body_hash_command("#APSLX"));
    TEST_ASSERT_FALSE(marcduino_is_body_hash_command("#APWFX,ok"));
    TEST_ASSERT_FALSE(marcduino_is_body_hash_command("#APXX"));
    TEST_ASSERT_FALSE(marcduino_is_body_hash_command(nullptr));

    // The ownership resolver reads the same list.
    TEST_ASSERT_EQUAL_INT((int)MarcduinoOwner::Body, (int)marcduinoCommandOwner("#APST"));
    TEST_ASSERT_EQUAL_INT((int)MarcduinoOwner::Body, (int)marcduinoCommandOwner("#APWF,ok"));
    TEST_ASSERT_EQUAL_INT((int)MarcduinoOwner::Dome, (int)marcduinoCommandOwner("#APSLX"));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_the_domes_stop_is_the_stop_post_api_seq_stop_sets);
    RUN_TEST(test_the_domes_stop_ends_a_running_sequence_and_starts_nothing);
    RUN_TEST(test_the_share_answer_sets_the_wifi_share_outcome);
    RUN_TEST(test_a_share_answer_by_udp_or_with_no_share_sent_changes_nothing);
    RUN_TEST(test_neither_line_is_a_line_the_body_does_not_know);
    RUN_TEST(test_the_body_hash_list_matches_the_whole_head);
    return UNITY_END();
}
