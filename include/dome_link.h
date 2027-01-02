// =============================================================================
// include/dome_link.h
//
// DomeLinkTask  --  bidirectional Marcduino serial link to the dome controller.
//
// Physical link: UART_PORT_DOME (Serial2), 9600 baud 8N1 (kBoardLaneWire_protor2link,
// include/board_lane_wire.h, which GET /api/identity reports), on PIN_DOME_TX /
// PIN_DOME_RX. The pins are per Board Variant (include/config.h); on artoo-esp32
// that is PCB header S3 ("Dome Control"), GPIO 33 TX / GPIO 34 RX. Connected
// over slip ring to AstroPixelsPlus.
//
// Responsibilities:
//   TX  --  each pass sends what the Arbiter's step says, in its order
//        (include/dome_link_arbiter.h): sleep sync, one command from
//        domeTxQueue, the #PAHB heartbeat at 1 Hz, and #PAID to a dome that
//        takes it. A WiFi share line takes the command's place.
//   RX  --  read CR-terminated lines from the dome UART; the dome's own link
//        lines (#APHB, #APST, #APWF) go to include/dome_link_rx.h, and the
//        rest through the Marcduino body parser (parseMarcduinoCommand) which
//        dispatches to AudioTask / ServoTask.
//   DomeLinkTask is the sole writer for dome-bound Marcduino TX; callers must
//   enqueue via domeQueueTx() and never write the dome UART directly. Inside
//   the task every slip-ring write goes through domeUartWrite(), which keeps
//   the one estimate of when the wire is idle (domeUartBusyUntilMs()).
//
// UART ownership contract -- board-dependent, keyed on PA_CAP_DEDICATED_AUDIO_UART:
//   - Capability 0 (artoo-esp32, three HP UARTs): the audio module's RX shares
//     this controller. DomeLinkTask owns it while the active transport is
//     UART, and releases it to audio RX on PIN_AUDIO_RX while the transport is
//     WiFi fallback. Arbitrated through domeUartAcquire()/domeUartRelease().
//   - Capability 1 (firebeetle2, five HP UARTs): audio has UART_PORT_AUDIO to
//     itself, so there is nothing to hand over. DomeLinkTask owns
//     UART_PORT_DOME for the whole boot and the handoff does not run (#254).
//
// Queue sends from real-time tasks must use domeQueueTx() (timeout 0).
//
// Dome Layout Cache:
//   DomeLinkTask maintains a cache of the dome's /api/dome/layout JSON (~24KB).
//   Web handlers call domeLayoutCacheReadChunk() to stream cached bytes out in
//   small pieces (non-blocking, no per-request buffer).
//   Call domeLayoutCacheRefreshRequested() to trigger an on-demand refresh.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

// config.h is reached transitively through robot_state.h, but the audio-claim
// helpers below are gated on PA_CAP_DEDICATED_AUDIO_UART, so name the
// dependency directly rather than letting a header reshuffle silently turn a
// #if into "capability absent".
#include "config.h"
#include "dome_peer.h"        // DomePeerLine, DomePeerView
#include "dome_wifi_share.h"  // DomeWifiShare
#include "robot_state.h"

// Status of the dome layout cache
struct DomeLayoutCacheStatus {
    bool has_data;       // Cache is valid and contains data
    size_t length;       // Size of cached JSON in bytes
    uint32_t fetched_at_ms;  // Timestamp when cache was last populated
    int last_http_status;    // HTTP status from last fetch attempt (0 = no attempt yet)
};

// -----------------------------------------------------------------------------
// DomeTxCmd  --  message placed on domeTxQueue.
// buf holds the Marcduino command WITHOUT the trailing \r.
// DomeLinkTask appends \r before writing to UART2.
// 64 bytes comfortably covers all Marcduino command lengths.
// -----------------------------------------------------------------------------
// origin says who queued it (DomeTxOrigin, include/dome_tx_halt.h): DomeLinkTask
// drops a Sequence Coordinator panel command while either halt holds (#502).
struct DomeTxCmd {
    char buf[64];
    uint8_t origin;
};

// The longest line domeQueueTx() carries whole. It copies into buf with
// strncpy and would queue a longer line cut short, so every door that
// forwards a builder's line refuses one longer than this instead (#449).
constexpr size_t DOME_TX_LINE_MAX = sizeof(DomeTxCmd::buf) - 1;

// Queue handle  --  defined in main.cpp alongside other queues.
extern QueueHandle_t domeTxQueue;

// domeTxQueue's depth. DomeLinkTask sends one command a pass (the Arbiter's
// send order), so a dense sequence step - 13 panel lines - can still be
// queued when a Stop, a preempt or a dome reconnect adds the run's finish:
// the logic, holo and visual resets, four lines sent best effort that are
// lost to a full queue (drainBestEffort(), src/tasks/sequence_dispatcher.cpp).
// 13 + 4 leaves room beside them; 24 is the next step up from the 16 this
// queue held while the task drained it whole every pass. Each place is a
// DomeTxCmd on the heap.
constexpr UBaseType_t DOME_TX_QUEUE_DEPTH = 24;

// -----------------------------------------------------------------------------
// domeLinkTask()  --  FreeRTOS task entry point.
// Pinned to Core 1, priority 3 (below ServoTask/DomeRotationTask; above SafetyMonitor).
// Stack: 3072 bytes.
// -----------------------------------------------------------------------------
void domeLinkTask(void* pvParameters);

// -----------------------------------------------------------------------------
// domeQueueTx()
// Non-blocking enqueue of a Marcduino command for TX to the dome.
// cmd should NOT include the trailing \r  --  DomeLinkTask appends it.
// Returns true if enqueued, false if queue was full, or if the line is one only
// DomeLinkTask itself writes: a body-to-dome link line (#PAID, #PAWF, #PAHB,
// by whole head) or a line with a control character inside it
// (domeLinkQueueRefuses(), include/dome_link_lines.h).
// Safe to call from any task with timeout 0.
// -----------------------------------------------------------------------------
bool domeQueueTx(const char* cmd);

// domeQueueTx() for the Sequence Coordinator's own commands: the same queue,
// marked DOME_TX_COORDINATOR, so DomeLinkTask drops a panel command of it that
// it would send while the estop is latched or the droid is asleep
// (domeTxHeldByHalt(), include/dome_tx_halt.h, #502).
bool domeQueueTxFromCoordinator(const char* cmd);

// True when a dome heartbeat has been seen within the timeout window.
bool domeConnected();

// -----------------------------------------------------------------------------
// What DomeLinkTask knows of the dome (include/dome_peer.h), from the copy it
// publishes after every pass. Any task; short critical sections, no blocking.
// -----------------------------------------------------------------------------

// Whether the dome takes a new link line of this kind now.
bool domeLinkPeerTakesLine(DomePeerLine kind);

// /api/status dome_link's dome peer keys.
void domeLinkPeerRead(DomePeerView* out);

// -----------------------------------------------------------------------------
// The WiFi share (include/dome_wifi_share.h). POST /api/dome/wifi-share asks
// domeWifiShareRefusal() first, then sets the one-shot request DomeLinkTask
// takes on its next pass. False when a request already waits.
// -----------------------------------------------------------------------------
bool domeLinkWifiShareRequest();

// The share as DomeLinkTask last published it.
void domeLinkWifiShareRead(DomeWifiShare* out);

// -----------------------------------------------------------------------------
// When the slip ring's wire is idle, by the one estimate domeUartWrite() keeps
// (domeLinkWireBusyUntil(), include/dome_link_arbiter.h): millis() at which
// the last line written is off the wire. DomeLinkTask only.
// -----------------------------------------------------------------------------
uint32_t domeUartBusyUntilMs();

// Dome layout cache accessors (thread-safe, non-blocking).

// Get current cache status (has_data, length, fetched_at_ms, last_http_status).
DomeLayoutCacheStatus domeLayoutCacheGetStatus();

// Copy up to maxLen bytes starting at offset from the cached layout into outBuf.
// fetchedAtMs pins the read to the cache generation observed via
// domeLayoutCacheGetStatus(): if the cache has since been refreshed (a
// different fetched_at_ms), this returns 0 rather than mixing bytes from two
// different fetches. Returns 0 if offset is out of range or the cache is empty.
// Intended for chunked response fillers (small maxLen per call) so no
// per-request buffer is needed. Thread-safe.
size_t domeLayoutCacheReadChunk(uint8_t* outBuf, size_t maxLen, size_t offset, uint32_t fetchedAtMs);

// Request an on-demand cache refresh. Returns false if throttled (within 30s of last fetch).
// DomeLinkTask will fetch on next WiFi-connected loop iteration if refresh is pending.
bool domeLayoutCacheRefreshRequested();

bool domeUartAcquire(DomeUartOwner requester);
void domeUartRelease(DomeUartOwner requester);
bool domeUartOwnedBy(DomeUartOwner owner);

// -----------------------------------------------------------------------------
// Audio-side claim on the UART controller an audio query needs.
//
// The arbiter above exists because two consumers share one controller. Whether
// they do is a Board Variant fact, so the audio backends ask through these two
// helpers rather than each calling domeUartAcquire() directly:
//
//   - Capability 0: borrow the dome link's controller. The claim can be
//     DENIED, and a denied claim is what AUDIO_RX_BLOCKED_BY_DOME_UART reports.
//   - Capability 1: audio owns UART_PORT_AUDIO outright, so the claim always
//     succeeds and no shared state is touched. Without this, the P4 in the
//     posture epic #182 calls primary -- dome link on its own serial UART --
//     would have every audio status query denied by an arbiter guarding a
//     controller audio no longer needs (#254).
//
// Paired: every audioUartClaim() that returns true owes an audioUartRelease().
// -----------------------------------------------------------------------------
inline bool audioUartClaim() {
#if PA_CAP_DEDICATED_AUDIO_UART
    return true;
#else
    return domeUartAcquire(DOME_UART_AUDIO);
#endif
}

inline void audioUartRelease() {
#if PA_CAP_DEDICATED_AUDIO_UART
    // Nothing was borrowed, so there is nothing to give back. Releasing here
    // would clear robotState.domeUartOwner out from under the dome link, which
    // holds the controller permanently on this board.
#else
    domeUartRelease(DOME_UART_AUDIO);
#endif
}
