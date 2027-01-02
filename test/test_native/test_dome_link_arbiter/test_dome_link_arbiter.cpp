// =============================================================================
// test/test_native/test_dome_link_arbiter/test_dome_link_arbiter.cpp
//
// Native timeline tests for the protoR2link Arbiter (ADR 0005).
//
// Slice 1 (issue #3): transport selection, probe cadence, and heartbeat gate.
// Slice 2 (issue #4): sleep-sync state machine.
// Slice 3 (issue #5): WiFi-fallback gating on UART boot contact.
// #507: mDNS peer lookup gate (domeLinkPeerLookupDue) and dome peer cache.
// #639: what one pass sends, in order, #PAID's cadence, and the wire estimate.
// =============================================================================

#include <unity.h>

#include "dome_link_arbiter.h"
#include "dome_tx_halt.h"

// =============================================================================
// Helpers
// =============================================================================

static DomeLinkArbiterInputs makeInputs(uint32_t nowMs,
                                        bool uartHbSeen    = false,
                                        bool staConnected  = false,
                                        bool peerKnown     = false,
                                        bool bodySleeping  = false,
                                        bool domeConnected = false) {
    DomeLinkArbiterInputs in = {};
    in.nowMs             = nowMs;
    in.uartHeartbeatSeen = uartHbSeen;
    in.staConnected      = staConnected;
    in.peerKnown         = peerKnown;
    in.bodySleeping      = bodySleeping;
    in.domeConnected     = domeConnected;
    return in;
}

void setUp() {}
void tearDown() {}

// =============================================================================
// Boot grace period
// =============================================================================

void test_boot_grace_stays_uart_before_timeout() {
    DomeLinkArbiterState s = {};

    // No UART heartbeat, no WiFi — within 5 s grace window.
    DomeLinkArbiterActions a = domeLinkArbiterStep(s, makeInputs(0));
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_UART, (int)a.txRoute);
    TEST_ASSERT_TRUE(a.acquireUart);
    TEST_ASSERT_FALSE(a.sendUartProbe);
    TEST_ASSERT_FALSE(a.releaseUartToAudio);

    a = domeLinkArbiterStep(s, makeInputs(kDomeLinkHeartbeatTimeoutMs - 1));
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_UART, (int)a.txRoute);
    TEST_ASSERT_TRUE(a.acquireUart);
}

// =============================================================================
// UART steady state
// =============================================================================

void test_uart_steady_state_while_heartbeat_fresh() {
    DomeLinkArbiterState s = {};

    // First heartbeat arrives at t=1000.
    DomeLinkArbiterActions a = domeLinkArbiterStep(s, makeInputs(1000, /*uartHbSeen=*/true));
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_UART, (int)a.txRoute);
    TEST_ASSERT_TRUE(a.acquireUart);
    TEST_ASSERT_FALSE(a.sendUartProbe);

    // Heartbeat seen again at t=2000 — still UART, no probe.
    a = domeLinkArbiterStep(s, makeInputs(2000, true));
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_UART, (int)a.txRoute);
    TEST_ASSERT_FALSE(a.sendUartProbe);
    TEST_ASSERT_FALSE(a.releaseUartToAudio);

    // t=5999, last HB at 2000 — within 5 s window (5999-2000=3999 < 5000).
    a = domeLinkArbiterStep(s, makeInputs(5999));
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_UART, (int)a.txRoute);
}

// =============================================================================
// WiFi fallback — UART never contacted this boot (uartEverSeen=false)
//
// Old behaviour (slice 1 pin, updated by slice 3 issue #5):
//   The 5 s UART timeout caused WiFi to become the steady-state transport
//   whenever WiFi peers were reachable, regardless of UART history.  This was
//   the known deviation accepted for v1.0.0.
//
// New behaviour (slice 3):
//   WiFi fallback is now allowed only when UART was never seen this boot.
//   This test still passes because uartEverSeen=false in a zero-init state.
// =============================================================================

void test_wifi_fallback_after_heartbeat_timeout() {
    DomeLinkArbiterState s = {};

    // Grace ends, UART never seen, WiFi available — fallback allowed.
    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(kDomeLinkHeartbeatTimeoutMs, false, /*sta=*/true, /*peer=*/true));
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_WIFI, (int)a.txRoute);
    TEST_ASSERT_FALSE(a.acquireUart);
    TEST_ASSERT_FALSE(s.uartEverSeen);
}

void test_wifi_not_used_without_sta_connection() {
    DomeLinkArbiterState s = {};

    // Grace expired but no WiFi — stays UART.
    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(kDomeLinkHeartbeatTimeoutMs, false, /*sta=*/false, /*peer=*/false));
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_UART, (int)a.txRoute);
    TEST_ASSERT_TRUE(a.acquireUart);
}

// =============================================================================
// Probe cadence (30 s interval / 150 ms window)
// =============================================================================

void test_probe_fires_after_30s_in_wifi_mode() {
    DomeLinkArbiterState s = {};

    // Settle into WiFi mode at t=5000.
    domeLinkArbiterStep(s, makeInputs(5000, false, true, true));

    // Probe fires when nowMs - lastUartProbeMs (0) >= 30000.
    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(kDomeLinkUartProbeIntervalMs, false, true, true));
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_WIFI, (int)a.txRoute);
    TEST_ASSERT_TRUE(a.acquireUart);
    TEST_ASSERT_TRUE(a.sendUartProbe);
    TEST_ASSERT_FALSE(a.releaseUartToAudio);
    TEST_ASSERT_EQUAL_UINT32(kDomeLinkUartProbeIntervalMs + kDomeLinkUartProbeWindowMs,
                             s.uartProbeWindowUntilMs);
}

void test_probe_window_expires_and_releases_uart() {
    DomeLinkArbiterState s = {};

    // Trigger probe at t=30000.
    domeLinkArbiterStep(s, makeInputs(kDomeLinkUartProbeIntervalMs, false, true, true));
    TEST_ASSERT_TRUE(s.uartProbeWindowUntilMs != 0);

    // One tick before expiry — no release yet.
    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(kDomeLinkUartProbeIntervalMs + kDomeLinkUartProbeWindowMs - 1,
                      false, true, true));
    TEST_ASSERT_FALSE(a.releaseUartToAudio);

    // At expiry — release fires.
    a = domeLinkArbiterStep(
        s, makeInputs(kDomeLinkUartProbeIntervalMs + kDomeLinkUartProbeWindowMs,
                      false, true, true));
    TEST_ASSERT_TRUE(a.releaseUartToAudio);
    TEST_ASSERT_FALSE(a.acquireUart);
    TEST_ASSERT_EQUAL_UINT32(0, s.uartProbeWindowUntilMs);
}

void test_probe_interval_repeats_after_30s() {
    DomeLinkArbiterState s = {};

    // First probe at t=30000, window expires.
    domeLinkArbiterStep(s, makeInputs(kDomeLinkUartProbeIntervalMs, false, true, true));
    domeLinkArbiterStep(
        s, makeInputs(kDomeLinkUartProbeIntervalMs + kDomeLinkUartProbeWindowMs,
                      false, true, true));

    // Second probe at t=60000.
    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(2 * kDomeLinkUartProbeIntervalMs, false, true, true));
    TEST_ASSERT_TRUE(a.sendUartProbe);
    TEST_ASSERT_TRUE(a.acquireUart);
}

// =============================================================================
// #APHB recovery from WiFi to UART
// =============================================================================

void test_aphb_recovery_switches_back_to_uart() {
    DomeLinkArbiterState s = {};

    // Enter WiFi, trigger probe at t=30000.
    domeLinkArbiterStep(s, makeInputs(5000, false, true, true));
    domeLinkArbiterStep(s, makeInputs(kDomeLinkUartProbeIntervalMs, false, true, true));

    // #APHB arrives within the probe window.
    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(kDomeLinkUartProbeIntervalMs + 50, /*uartHbSeen=*/true, true, true));
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_UART, (int)a.txRoute);
    TEST_ASSERT_TRUE(a.acquireUart);
    TEST_ASSERT_FALSE(a.releaseUartToAudio);
    TEST_ASSERT_EQUAL_UINT32(0, s.uartProbeWindowUntilMs);
}

// =============================================================================
// 1 Hz heartbeat gate
// =============================================================================

void test_heartbeat_fires_at_1hz() {
    DomeLinkArbiterState s = {};

    DomeLinkArbiterActions a = domeLinkArbiterStep(s, makeInputs(999));
    TEST_ASSERT_FALSE(a.sendHeartbeat);

    a = domeLinkArbiterStep(s, makeInputs(1000));
    TEST_ASSERT_TRUE(a.sendHeartbeat);

    a = domeLinkArbiterStep(s, makeInputs(1999));
    TEST_ASSERT_FALSE(a.sendHeartbeat);

    a = domeLinkArbiterStep(s, makeInputs(2000));
    TEST_ASSERT_TRUE(a.sendHeartbeat);
}

// =============================================================================
// Sleep-sync state machine (issue #4)
// =============================================================================

void test_sleep_sync_sent_on_first_connect_awake() {
    DomeLinkArbiterState s = {};

    // Dome connects while body is awake — SendWake fires.
    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(1000, true, false, false, /*sleeping=*/false, /*domeConn=*/true));
    TEST_ASSERT_EQUAL_INT((int)SleepSyncAction::SendWake, (int)a.sleepSync);
    TEST_ASSERT_TRUE(s.sleepSynced);
    TEST_ASSERT_FALSE(s.lastSyncedSleepMode);

    // Already synced — no re-send next tick.
    a = domeLinkArbiterStep(s, makeInputs(1010, false, false, false, false, true));
    TEST_ASSERT_EQUAL_INT((int)SleepSyncAction::None, (int)a.sleepSync);
}

void test_sleep_sync_sent_on_first_connect_sleeping() {
    DomeLinkArbiterState s = {};

    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(1000, true, false, false, /*sleeping=*/true, /*domeConn=*/true));
    TEST_ASSERT_EQUAL_INT((int)SleepSyncAction::SendSleep, (int)a.sleepSync);
    TEST_ASSERT_TRUE(s.lastSyncedSleepMode);
}

void test_sleep_sync_resent_on_reconnect() {
    DomeLinkArbiterState s = {};

    // Connect and sync.
    domeLinkArbiterStep(s, makeInputs(1000, true, false, false, false, true));
    TEST_ASSERT_TRUE(s.sleepSynced);

    // Disconnect — sleepSynced resets.
    domeLinkArbiterStep(s, makeInputs(2000, false, false, false, false, /*domeConn=*/false));
    TEST_ASSERT_FALSE(s.sleepSynced);

    // Reconnect — sync fires again.
    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(3000, false, false, false, false, true));
    TEST_ASSERT_EQUAL_INT((int)SleepSyncAction::SendWake, (int)a.sleepSync);
}

void test_sleep_sync_resent_on_mode_change() {
    DomeLinkArbiterState s = {};

    // Synced awake.
    domeLinkArbiterStep(s, makeInputs(1000, true, false, false, false, true));

    // Body goes to sleep — resend.
    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(2000, false, false, false, /*sleeping=*/true, true));
    TEST_ASSERT_EQUAL_INT((int)SleepSyncAction::SendSleep, (int)a.sleepSync);
    TEST_ASSERT_TRUE(s.lastSyncedSleepMode);

    // Same mode next tick — no re-send.
    a = domeLinkArbiterStep(s, makeInputs(3000, false, false, false, true, true));
    TEST_ASSERT_EQUAL_INT((int)SleepSyncAction::None, (int)a.sleepSync);
}

void test_sleep_sync_not_sent_while_dome_disconnected() {
    DomeLinkArbiterState s = {};

    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(1000, false, false, false, true, /*domeConn=*/false));
    TEST_ASSERT_EQUAL_INT((int)SleepSyncAction::None, (int)a.sleepSync);
}

void test_sleep_sync_not_resent_while_already_synced() {
    DomeLinkArbiterState s = {};

    // Connect and sync awake.
    domeLinkArbiterStep(s, makeInputs(1000, true, false, false, false, true));
    TEST_ASSERT_TRUE(s.sleepSynced);

    // Same mode, still connected — no re-send on subsequent ticks.
    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(2000, false, false, false, false, true));
    TEST_ASSERT_EQUAL_INT((int)SleepSyncAction::None, (int)a.sleepSync);

    a = domeLinkArbiterStep(s, makeInputs(3000, false, false, false, false, true));
    TEST_ASSERT_EQUAL_INT((int)SleepSyncAction::None, (int)a.sleepSync);
}

// =============================================================================
// WiFi-fallback gating on UART boot contact (issue #5)
//
// Once UART establishes contact this boot, WiFi fallback is suppressed. The
// arbiter stays on UART and probes via the normal 1 Hz heartbeat rather than
// switching to WiFi.
// =============================================================================

void test_wifi_fallback_suppressed_after_uart_contact() {
    DomeLinkArbiterState s = {};

    // UART heartbeat received at t=1000 — contact established.
    domeLinkArbiterStep(s, makeInputs(1000, /*uartHbSeen=*/true, true, true));
    TEST_ASSERT_TRUE(s.uartEverSeen);

    // UART goes stale at t=7000 (7000-1000=6000 > 5000 timeout).
    // WiFi peers available — fallback must be suppressed.
    // sendHeartbeat verifies the arbiter continues probing via 1 Hz heartbeat.
    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(7000, false, /*sta=*/true, /*peer=*/true));
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_UART, (int)a.txRoute);
    TEST_ASSERT_TRUE(a.acquireUart);
    TEST_ASSERT_TRUE(a.sendHeartbeat);
}

void test_wifi_fallback_allowed_when_uart_never_seen() {
    // uartEverSeen=false (zero-init) — WiFi fallback unchanged.
    DomeLinkArbiterState s = {};

    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(kDomeLinkHeartbeatTimeoutMs, false, true, true));
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_WIFI, (int)a.txRoute);
}

void test_uart_recovery_from_wifi_probe_sets_uart_ever_seen() {
    DomeLinkArbiterState s = {};

    // Enter WiFi fallback (UART never seen), probe fires at t=30000.
    domeLinkArbiterStep(s, makeInputs(5000, false, true, true));
    domeLinkArbiterStep(s, makeInputs(kDomeLinkUartProbeIntervalMs, false, true, true));

    // #APHB arrives — recovery to UART, uartEverSeen latches.
    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(kDomeLinkUartProbeIntervalMs + 50, /*uartHbSeen=*/true, true, true));
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_UART, (int)a.txRoute);
    TEST_ASSERT_TRUE(s.uartEverSeen);

    // UART goes stale again — WiFi fallback suppressed because uartEverSeen.
    a = domeLinkArbiterStep(
        s, makeInputs(kDomeLinkUartProbeIntervalMs + 50 + kDomeLinkHeartbeatTimeoutMs + 1,
                      false, true, true));
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_UART, (int)a.txRoute);
}

// =============================================================================
// Peer lookup gate (#507)
// =============================================================================

static DomeLinkPeerLookupInputs makeLookup(uint32_t nowMs, uint32_t lastLookupMs,
                                           bool manual = false, bool sta = true,
                                           bool peerKnown = false, bool answering = false) {
    DomeLinkPeerLookupInputs in = {};
    in.nowMs         = nowMs;
    in.lastLookupMs  = lastLookupMs;
    in.manualPeerIp  = manual;
    in.staConnected  = sta;
    in.peerKnown     = peerKnown;
    in.peerAnswering = answering;
    return in;
}

void test_peer_lookup_due_on_cadence_when_searching() {
    DomeLinkArbiterState s = {};
    TEST_ASSERT_FALSE(domeLinkPeerLookupDue(s, makeLookup(kDomeLinkPeerLookupIntervalMs - 1, 0)));
    TEST_ASSERT_TRUE(domeLinkPeerLookupDue(s, makeLookup(kDomeLinkPeerLookupIntervalMs, 0)));
    TEST_ASSERT_FALSE(domeLinkPeerLookupDue(s, makeLookup(12000, 10000)));
    TEST_ASSERT_TRUE(domeLinkPeerLookupDue(s, makeLookup(15000, 10000)));
}

void test_peer_lookup_not_due_without_sta() {
    DomeLinkArbiterState s = {};
    TEST_ASSERT_FALSE(domeLinkPeerLookupDue(s, makeLookup(60000, 0, false, /*sta=*/false)));
}

void test_peer_lookup_not_due_with_manual_peer_ip() {
    DomeLinkArbiterState s = {};
    TEST_ASSERT_FALSE(domeLinkPeerLookupDue(s, makeLookup(60000, 0, /*manual=*/true)));
}

void test_peer_lookup_not_due_once_uart_seen() {
    DomeLinkArbiterState s = {};
    domeLinkArbiterStep(s, makeInputs(1000, /*uartHbSeen=*/true, true, false));
    TEST_ASSERT_TRUE(s.uartEverSeen);

    // UART later goes quiet and the dome is gone: still no lookup this boot,
    // because the WiFi fallback cannot reopen.
    domeLinkArbiterStep(s, makeInputs(60000, false, true, false));
    TEST_ASSERT_FALSE(domeLinkPeerLookupDue(s, makeLookup(60000, 0)));
}

void test_peer_lookup_not_due_while_known_peer_answers_then_back_when_quiet() {
    DomeLinkArbiterState s = {};
    TEST_ASSERT_FALSE(domeLinkPeerLookupDue(
        s, makeLookup(60000, 0, false, true, /*peerKnown=*/true, /*answering=*/true)));
    // Cached address goes quiet (dome off, or it moved): lookup comes back.
    TEST_ASSERT_TRUE(domeLinkPeerLookupDue(
        s, makeLookup(60000, 0, false, true, /*peerKnown=*/true, /*answering=*/false)));
}

void test_wifi_fallback_still_engages_when_uart_never_heard() {
    DomeLinkArbiterState s = {};
    // Slip ring disconnected: no #APHB ever. Lookup is due and finds the peer.
    TEST_ASSERT_TRUE(domeLinkPeerLookupDue(s, makeLookup(kDomeLinkPeerLookupIntervalMs, 0)));
    DomeLinkArbiterActions a = domeLinkArbiterStep(
        s, makeInputs(kDomeLinkHeartbeatTimeoutMs, false, /*sta=*/true, /*peerKnown=*/true));
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_WIFI, (int)a.txRoute);
    TEST_ASSERT_FALSE(s.uartEverSeen);
    // Not yet answering: the search continues on cadence.
    TEST_ASSERT_TRUE(domeLinkPeerLookupDue(
        s, makeLookup(2 * kDomeLinkPeerLookupIntervalMs, kDomeLinkPeerLookupIntervalMs,
                      false, true, true, false)));
}

// =============================================================================
// Dome peer cache (#507): the review scenarios
// =============================================================================

static const uint32_t kIpA = 0x0A00000Au;  // any two distinct non-zero IPv4 values
static const uint32_t kIpB = 0x0B00000Au;
static const uint32_t kIpC = 0x0C00000Au;

void test_peer_cache_cleared_manual_peer_reopens_lookup() {
    // Codex review: manual A answering, setting cleared, dome named B elsewhere.
    DomeLinkArbiterState s = {};
    DomeLinkPeerCache c = {};
    TEST_ASSERT_FALSE(domeLinkPeerCacheBeginTick(c, s, 10000, true, kIpA));
    TEST_ASSERT_TRUE(c.known);
    domeLinkPeerCacheHeartbeat(c, kIpA, 10000);
    TEST_ASSERT_TRUE(domeLinkPeerAnswering(c, 10000));

    // Cleared: A keeps sending, but the lookup runs and B replaces A.
    TEST_ASSERT_TRUE(domeLinkPeerCacheBeginTick(c, s, 10010, true, 0));
    TEST_ASSERT_FALSE(c.known);
    TEST_ASSERT_FALSE(c.manual);
    domeLinkPeerCacheHeartbeat(c, kIpA, 10010);
    TEST_ASSERT_FALSE(domeLinkPeerAnswering(c, 10010));
    domeLinkPeerCacheLookupResult(c, kIpB);
    TEST_ASSERT_TRUE(c.known);
    TEST_ASSERT_EQUAL_UINT32(kIpB, c.ipV4);
}

void test_peer_cache_heartbeat_from_moved_dome_does_not_count() {
    // code-reviewer: the dome moved to C and keeps sending; cached A is stale.
    DomeLinkArbiterState s = {};
    DomeLinkPeerCache c = {};
    TEST_ASSERT_TRUE(domeLinkPeerCacheBeginTick(c, s, 5000, true, 0));
    domeLinkPeerCacheLookupResult(c, kIpA);
    domeLinkPeerCacheHeartbeat(c, kIpA, 5100);
    TEST_ASSERT_FALSE(domeLinkPeerCacheBeginTick(c, s, 9000, true, 0));  // A answering

    // From here only C sends. Once A's last heartbeat is older than the
    // timeout, the lookup is due again.
    for (uint32_t t = 9000; t < 5100 + kDomeLinkHeartbeatTimeoutMs; t += 1000) {
        domeLinkPeerCacheHeartbeat(c, kIpC, t);
    }
    TEST_ASSERT_TRUE(domeLinkPeerCacheBeginTick(c, s, 5100 + kDomeLinkHeartbeatTimeoutMs, true, 0));
    domeLinkPeerCacheLookupResult(c, kIpC);
    TEST_ASSERT_EQUAL_UINT32(kIpC, c.ipV4);
}

void test_peer_cache_new_address_drops_old_heartbeat_stamp() {
    DomeLinkArbiterState s = {};
    DomeLinkPeerCache c = {};
    domeLinkPeerCacheBeginTick(c, s, 5000, true, 0);
    domeLinkPeerCacheLookupResult(c, kIpA);
    domeLinkPeerCacheHeartbeat(c, kIpA, 5000);
    domeLinkPeerCacheLookupResult(c, kIpB);
    TEST_ASSERT_FALSE(domeLinkPeerAnswering(c, 5001));
    // Same address again keeps the stamp.
    domeLinkPeerCacheHeartbeat(c, kIpB, 5002);
    domeLinkPeerCacheLookupResult(c, kIpB);
    TEST_ASSERT_TRUE(domeLinkPeerAnswering(c, 5003));
}

void test_peer_cache_manual_address_change_drops_stamp() {
    DomeLinkArbiterState s = {};
    DomeLinkPeerCache c = {};
    domeLinkPeerCacheBeginTick(c, s, 1000, true, kIpA);
    domeLinkPeerCacheHeartbeat(c, kIpA, 1000);
    domeLinkPeerCacheBeginTick(c, s, 1010, true, kIpB);
    TEST_ASSERT_EQUAL_UINT32(kIpB, c.ipV4);
    TEST_ASSERT_FALSE(domeLinkPeerAnswering(c, 1010));
}

void test_peer_cache_lookup_miss_keeps_peer() {
    DomeLinkArbiterState s = {};
    DomeLinkPeerCache c = {};
    domeLinkPeerCacheBeginTick(c, s, 5000, true, 0);
    domeLinkPeerCacheLookupResult(c, kIpA);
    TEST_ASSERT_TRUE(domeLinkPeerCacheBeginTick(c, s, 10000, true, 0));
    domeLinkPeerCacheLookupResult(c, 0);
    TEST_ASSERT_TRUE(c.known);
    TEST_ASSERT_EQUAL_UINT32(kIpA, c.ipV4);
}

void test_peer_cache_sta_loss_forgets_peer() {
    DomeLinkArbiterState s = {};
    DomeLinkPeerCache c = {};
    domeLinkPeerCacheBeginTick(c, s, 5000, true, 0);
    domeLinkPeerCacheLookupResult(c, kIpA);
    domeLinkPeerCacheHeartbeat(c, kIpA, 5000);
    TEST_ASSERT_FALSE(domeLinkPeerCacheBeginTick(c, s, 5010, false, 0));
    TEST_ASSERT_FALSE(c.known);
    TEST_ASSERT_FALSE(domeLinkPeerAnswering(c, 5010));
}

void test_peer_cache_no_lookup_after_uart_seen_even_when_manual_cleared() {
    DomeLinkArbiterState s = {};
    domeLinkArbiterStep(s, makeInputs(1000, /*uartHbSeen=*/true, true, false));
    DomeLinkPeerCache c = {};
    domeLinkPeerCacheBeginTick(c, s, 2000, true, kIpA);
    TEST_ASSERT_FALSE(domeLinkPeerCacheBeginTick(c, s, 60000, true, 0));
}

// =============================================================================
// Test runner
// =============================================================================

// =============================================================================
// #639: the send order, #PAID, and the wire estimate
// =============================================================================

namespace {

constexpr uint32_t kBodyIp = (10u << 24) | 20u;
constexpr uint32_t kDomeIp = (10u << 24) | 30u;

// A pass on the slip ring, with the dome answering.
DomeLinkArbiterInputs uartPass(uint32_t nowMs) {
    DomeLinkArbiterInputs in = makeInputs(nowMs, /*uartHbSeen=*/true, false, false, false, /*domeConnected=*/true);
    in.bodyIp = kBodyIp;
    in.domeIp = kDomeIp;
    return in;
}

bool sends(const DomeLinkArbiterActions& a, DomeLinkSend what) {
    for (uint8_t i = 0; i < a.sendCount; i++) {
        if (a.sends[i] == what) {
            return true;
        }
    }
    return false;
}

}  // namespace

void test_one_pass_sends_sleep_sync_one_command_the_heartbeat_then_paid() {
    DomeLinkArbiterState s = {};
    uint32_t queued = 3;
    DomeLinkArbiterInputs in = uartPass(6000);
    in.commandQueued = queued > 0;
    in.domeTakesPaId = true;
    DomeLinkArbiterActions a = domeLinkArbiterStep(s, in);
    TEST_ASSERT_EQUAL_UINT8(4, a.sendCount);
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSend::kSleepSync, (int)a.sends[0]);
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSend::kCommand, (int)a.sends[1]);
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSend::kHeartbeat, (int)a.sends[2]);
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSend::kPaId, (int)a.sends[3]);
    queued--;

    // The next two passes send one command each, and nothing else is due.
    for (uint32_t pass = 1; pass <= 2; pass++) {
        in = uartPass(6000 + pass * 10);
        in.commandQueued = queued > 0;
        in.domeTakesPaId = true;
        a = domeLinkArbiterStep(s, in);
        TEST_ASSERT_EQUAL_UINT8(1, a.sendCount);
        TEST_ASSERT_EQUAL_INT((int)DomeLinkSend::kCommand, (int)a.sends[0]);
        queued--;
    }
    in = uartPass(6030);
    in.commandQueued = queued > 0;
    in.domeTakesPaId = true;
    a = domeLinkArbiterStep(s, in);
    TEST_ASSERT_EQUAL_UINT8(0, a.sendCount);
}

void test_a_halt_still_holds_back_a_coordinator_panel_command() {
    // The pass's one command is the first the halt does not hold: the shell
    // drops a held one without using the slot (src/tasks/dome_link.cpp).
    TEST_ASSERT_TRUE(domeTxHeldByHalt(DOME_TX_COORDINATOR, ":OP01", /*estop=*/true, false));
    TEST_ASSERT_TRUE(domeTxHeldByHalt(DOME_TX_COORDINATOR, ":CL00", false, /*sleep=*/true));
    TEST_ASSERT_FALSE(domeTxHeldByHalt(DOME_TX_OTHER, ":OP01", true, false));
    TEST_ASSERT_FALSE(domeTxHeldByHalt(DOME_TX_COORDINATOR, "@0T1", true, false));
}

void test_a_share_line_takes_the_commands_place_on_the_slip_ring_only() {
    DomeLinkArbiterState s = {};
    DomeLinkArbiterInputs in = uartPass(6000);
    in.commandQueued = true;
    in.shareLineDue = true;
    DomeLinkArbiterActions a = domeLinkArbiterStep(s, in);
    TEST_ASSERT_TRUE(sends(a, DomeLinkSend::kShareLine));
    TEST_ASSERT_FALSE(sends(a, DomeLinkSend::kCommand));
    TEST_ASSERT_FALSE(a.abortShare);

    // On WiFi a share line never goes: the share is given up.
    DomeLinkArbiterState w = {};
    in = makeInputs(6000, false, /*sta=*/true, /*peer=*/true, false, true);
    in.shareLineDue = true;
    in.commandQueued = true;
    a = domeLinkArbiterStep(w, in);
    TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_WIFI, (int)a.txRoute);
    TEST_ASSERT_FALSE(sends(a, DomeLinkSend::kShareLine));
    TEST_ASSERT_TRUE(a.abortShare);
    TEST_ASSERT_TRUE(sends(a, DomeLinkSend::kCommand));
}

void test_paid_goes_at_once_then_once_a_minute_on_the_slip_ring() {
    DomeLinkArbiterState s = {};
    DomeLinkArbiterInputs in = uartPass(6000);
    in.domeTakesPaId = true;
    TEST_ASSERT_TRUE(domeLinkArbiterStep(s, in).sendPaId);
    for (uint32_t t = 6010; t < 66000; t += 1000) {
        in = uartPass(t);
        in.domeTakesPaId = true;
        TEST_ASSERT_FALSE(domeLinkArbiterStep(s, in).sendPaId);
    }
    in = uartPass(66000);
    in.domeTakesPaId = true;
    TEST_ASSERT_TRUE(domeLinkArbiterStep(s, in).sendPaId);

    // At once when the dome's address changes, and when the body's does.
    in = uartPass(67000);
    in.domeTakesPaId = true;
    in.domeIp = kDomeIp + 1;
    TEST_ASSERT_TRUE(domeLinkArbiterStep(s, in).sendPaId);
    in = uartPass(68000);
    in.domeTakesPaId = true;
    in.domeIp = kDomeIp + 1;
    in.bodyIp = kBodyIp + 1;
    TEST_ASSERT_TRUE(domeLinkArbiterStep(s, in).sendPaId);
}

void test_paid_never_goes_to_a_dome_that_does_not_take_it_or_without_an_address() {
    DomeLinkArbiterState s = {};
    DomeLinkArbiterInputs in = uartPass(6000);
    in.domeTakesPaId = false;
    TEST_ASSERT_FALSE(domeLinkArbiterStep(s, in).sendPaId);
    in = uartPass(6010);
    in.domeTakesPaId = true;
    in.bodyIp = 0;
    TEST_ASSERT_FALSE(domeLinkArbiterStep(s, in).sendPaId);

    // A dome that stops taking it, and takes it again, is sent it at once.
    in = uartPass(6020);
    in.domeTakesPaId = true;
    TEST_ASSERT_TRUE(domeLinkArbiterStep(s, in).sendPaId);
    in = uartPass(6030);
    in.domeTakesPaId = false;
    TEST_ASSERT_FALSE(domeLinkArbiterStep(s, in).sendPaId);
    in = uartPass(6040);
    in.domeTakesPaId = true;
    TEST_ASSERT_TRUE(domeLinkArbiterStep(s, in).sendPaId);
}

void test_paid_never_goes_on_wifi() {
    DomeLinkArbiterState s = {};
    for (uint32_t t = 6000; t < 200000; t += 1000) {
        DomeLinkArbiterInputs in = makeInputs(t, false, /*sta=*/true, /*peer=*/true, false, true);
        in.domeTakesPaId = true;
        in.bodyIp = kBodyIp;
        in.domeIp = kDomeIp;
        const DomeLinkArbiterActions a = domeLinkArbiterStep(s, in);
        TEST_ASSERT_EQUAL_INT(DOME_LINK_TRANSPORT_WIFI, (int)a.txRoute);
        TEST_ASSERT_FALSE(a.sendPaId);
    }
}

void test_a_bare_dome_gets_todays_lines_in_todays_order() {
    // AstroPixelsPlus: sleep sync, the queue, the heartbeat; no #PAID.
    DomeLinkArbiterState s = {};
    DomeLinkArbiterInputs in = uartPass(6000);
    in.commandQueued = true;
    const DomeLinkArbiterActions a = domeLinkArbiterStep(s, in);
    TEST_ASSERT_EQUAL_UINT8(3, a.sendCount);
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSend::kSleepSync, (int)a.sends[0]);
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSend::kCommand, (int)a.sends[1]);
    TEST_ASSERT_EQUAL_INT((int)DomeLinkSend::kHeartbeat, (int)a.sends[2]);
    TEST_ASSERT_FALSE(a.sendPaId);
}

void test_the_wire_estimate_adds_each_line_and_starts_from_now_once_idle() {
    const uint32_t now = 100000;
    // 20 characters and a CR at 9600 baud: 21.9 ms, 22; 5 and a CR: 6.25, 7.
    uint32_t busy = domeLinkWireBusyUntil(0, now, 20);
    TEST_ASSERT_EQUAL_UINT32(now + 22, busy);
    busy = domeLinkWireBusyUntil(busy, now, 5);
    TEST_ASSERT_EQUAL_UINT32(now + 22 + 7, busy);
    // Once the wire went idle, the next line starts from now.
    TEST_ASSERT_EQUAL_UINT32(now + 500 + 7, domeLinkWireBusyUntil(busy, now + 500, 5));
    // Across the millis() wrap.
    TEST_ASSERT_EQUAL_UINT32(5u + 7u, domeLinkWireBusyUntil(0xFFFFFFF0u, 5, 5));
}

int main() {
    UNITY_BEGIN();

    // Slice 1 — transport selection + probe + heartbeat
    RUN_TEST(test_boot_grace_stays_uart_before_timeout);
    RUN_TEST(test_uart_steady_state_while_heartbeat_fresh);
    RUN_TEST(test_wifi_fallback_after_heartbeat_timeout);
    RUN_TEST(test_wifi_not_used_without_sta_connection);
    RUN_TEST(test_probe_fires_after_30s_in_wifi_mode);
    RUN_TEST(test_probe_window_expires_and_releases_uart);
    RUN_TEST(test_probe_interval_repeats_after_30s);
    RUN_TEST(test_aphb_recovery_switches_back_to_uart);
    RUN_TEST(test_heartbeat_fires_at_1hz);

    // Slice 2 — sleep-sync state machine
    RUN_TEST(test_sleep_sync_sent_on_first_connect_awake);
    RUN_TEST(test_sleep_sync_sent_on_first_connect_sleeping);
    RUN_TEST(test_sleep_sync_not_resent_while_already_synced);
    RUN_TEST(test_sleep_sync_resent_on_reconnect);
    RUN_TEST(test_sleep_sync_resent_on_mode_change);
    RUN_TEST(test_sleep_sync_not_sent_while_dome_disconnected);

    // Slice 3 — WiFi fallback gating on UART boot contact
    RUN_TEST(test_wifi_fallback_suppressed_after_uart_contact);
    RUN_TEST(test_wifi_fallback_allowed_when_uart_never_seen);
    RUN_TEST(test_uart_recovery_from_wifi_probe_sets_uart_ever_seen);

    RUN_TEST(test_peer_lookup_due_on_cadence_when_searching);
    RUN_TEST(test_peer_lookup_not_due_without_sta);
    RUN_TEST(test_peer_lookup_not_due_with_manual_peer_ip);
    RUN_TEST(test_peer_lookup_not_due_once_uart_seen);
    RUN_TEST(test_peer_lookup_not_due_while_known_peer_answers_then_back_when_quiet);
    RUN_TEST(test_wifi_fallback_still_engages_when_uart_never_heard);

    RUN_TEST(test_peer_cache_cleared_manual_peer_reopens_lookup);
    RUN_TEST(test_peer_cache_heartbeat_from_moved_dome_does_not_count);
    RUN_TEST(test_peer_cache_new_address_drops_old_heartbeat_stamp);
    RUN_TEST(test_peer_cache_manual_address_change_drops_stamp);
    RUN_TEST(test_peer_cache_lookup_miss_keeps_peer);
    RUN_TEST(test_peer_cache_sta_loss_forgets_peer);
    RUN_TEST(test_peer_cache_no_lookup_after_uart_seen_even_when_manual_cleared);

    // #639: the send order, #PAID, and the wire estimate
    RUN_TEST(test_one_pass_sends_sleep_sync_one_command_the_heartbeat_then_paid);
    RUN_TEST(test_a_halt_still_holds_back_a_coordinator_panel_command);
    RUN_TEST(test_a_share_line_takes_the_commands_place_on_the_slip_ring_only);
    RUN_TEST(test_paid_goes_at_once_then_once_a_minute_on_the_slip_ring);
    RUN_TEST(test_paid_never_goes_to_a_dome_that_does_not_take_it_or_without_an_address);
    RUN_TEST(test_paid_never_goes_on_wifi);
    RUN_TEST(test_a_bare_dome_gets_todays_lines_in_todays_order);
    RUN_TEST(test_the_wire_estimate_adds_each_line_and_starts_from_now_once_idle);

    return UNITY_END();
}
