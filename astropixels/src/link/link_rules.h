// =============================================================================
// astropixels/src/link/link_rules.h
//
// The dome's side of protoR2link, pure: a step function over explicit state,
// in the shape of the body's Arbiter (ADR 0005): no Arduino, no ESP-IDF, the
// actions plain data. The link task (dome_link.h) reads the ports, calls the
// step, and does what comes back.
//
//   - The heartbeat, #APHB,fw=p2a,v=<version>,w=<wifi>,ip=<address>
//     (include/dome_link_lines.h): on the slip ring once a second always, and
//     in the pass the body's #PAHB arrives there, so the body finds the slip
//     ring inside its 150 ms probe window: the body listens only from its
//     #PAHB on, so a beat already on the wire is not an answer. By UDP once a
//     second to the body peer, when one is known.
//   - The shown transport: uart while a serial #PAHB came within 5000 ms, else
//     wifi while a UDP one did, else disconnected.
//   - The UDP peer, in order: the manual body IP, the #PAID address, the last
//     UDP #PAHB sender, then an mDNS answer for artoo or firebeetle2, asked in
//     turn every 10000 ms while no peer is known.
//   - The dome's own lines to the body (domeLinkSend(), dome_link.h): one a
//     pass, on the shown transport - the slip ring while it has room, UDP to
//     the peer - and dropped while the link is disconnected.
//   - "From the linked body" (domeLineFromBody()): the one definition, earned
//     only through the slip ring. Later slices read the flag, and define no
//     rule of their own. The dome trusts every line on the slip ring while the
//     body's #PAHB is fresh there; keeping other hosts' link lines off it is
//     the body's part.
//
// Losing the link changes nothing else: no estop, no movement. The actions
// hold nothing that could act on a part.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "../net/wifi_rules.h"
#include "board_lane_wire.h"
#include "dome_link_lines.h"
#include "dome_link_transport.h"

// Where a line came in.
enum class DomeLineSource : uint8_t {
    kSerial,  // the slip ring
    kUdp,     // UDP 4901
    kUsb,     // the USB port
    kApiCmd,  // POST /api/cmd
};

constexpr uint16_t kDomeLinkUdpPort = 4901;
constexpr uint32_t kDomeBodyLinkHeartbeatMs = 1000;
// A heartbeat this old no longer holds its transport, nor the serial flag.
constexpr uint32_t kDomeBodyLinkTimeoutMs = 5000;
constexpr uint32_t kDomeBodyLinkLookupMs = 10000;
// The longest line and its CR at the slip ring's baud, 8N1 being ten bits a
// character, rounded up: 67 ms. Serial2 has no transmit ring buffer
// (HardwareSerial's default), so a write waits whenever the UART's 128-byte
// FIFO cannot take the line: two of the longest fit, a third may not. The step
// sends a serial line only while at most one is still on the wire, counted
// from the time it is handed, which the link task takes just before the write.
// Every line counts at 64 characters against at most 62 real ones, about
// 2.4 ms spare a line, so a write waits only if the task was held between the
// step and the write for longer than that, and then for about that hold less
// the spare: a few ms at worst, whatever a run of #PAHB asks.
constexpr uint32_t kDomeSerialLineMs =
    ((uint32_t)(kDomeLinkLineMax + 1) * 10u * 1000u + kBoardLaneWire_protor2link.baud - 1u) /
    kBoardLaneWire_protor2link.baud;

// The two names the body answers mDNS for: its two boards' default names.
constexpr const char* const kDomeBodyMdnsNames[] = {"artoo", "firebeetle2"};
constexpr size_t kDomeBodyMdnsNameCount = sizeof(kDomeBodyMdnsNames) / sizeof(kDomeBodyMdnsNames[0]);

// Where the UDP peer came from: link.peerSource.
enum class DomeLinkPeerSource : uint8_t { kNone, kManual, kPaid, kSender, kMdns };

const char* domeLinkPeerSourceWord(DomeLinkPeerSource source);
// uart, wifi or disconnected: the body's words for dome_link.transport.
const char* domeLinkTransportWord(DomeLinkTransport transport);

struct DomeBodyLinkState {
    bool serialHbEver;
    uint32_t lastSerialHbMs;  // the last serial #PAHB
    bool udpHbEver;
    uint32_t lastUdpHbMs;     // the last UDP #PAHB
    uint32_t udpSenderIp;     // its sender; 0 is none
    bool serialTxEver;
    uint32_t lastSerialTxMs;
    bool serialAnswerOwed;      // a serial #PAHB is not answered yet
    uint32_t serialBusyUntilMs; // when the lines written so far are off the wire
    bool udpTxEver;
    uint32_t lastUdpTxMs;
    bool lookupEver;
    uint32_t lastLookupMs;
    uint8_t nextLookup;       // index into kDomeBodyMdnsNames
    uint32_t mdnsIp;          // the last mDNS answer; 0 is none
};

struct DomeBodyLinkInputs {
    uint32_t nowMs;
    bool serialHbSeen;      // a #PAHB came on the slip ring since the last step
    bool udpHbSeen;         // a #PAHB came by UDP since the last step
    uint32_t udpSenderIp;   // and from this address
    bool wifiUp;            // the dome has an address
    bool lookupAllowed;     // mDNS runs: joined to a network
    uint32_t manualBodyIp;  // set on the WiFi page; 0 is none
    uint32_t paidBodyIp;    // heard on the slip ring; 0 is none
    uint32_t mdnsAnswerIp;  // a lookup answered since the last step; 0 is none
    bool queuedLine;        // domeLinkSend() holds a line for the body
};

// Where this pass sends the first line domeLinkSend() holds.
enum class DomeLinkSendRoute : uint8_t {
    kNone,    // nothing held, or the slip ring has no room yet: it waits
    kSerial,  // on the slip ring
    kUdp,     // by UDP to udpPeerIp
    kDrop,    // the link is disconnected: dropped, and counted
};

struct DomeBodyLinkActions {
    bool sendSerialHb;
    bool sendUdpHb;
    uint32_t udpPeerIp;  // where UDP lines go; 0 is nowhere
    DomeLinkPeerSource peerSource;
    bool lookupDue;      // start an mDNS lookup of lookupName
    const char* lookupName;
    DomeLinkTransport shown;
    DomeLinkSendRoute sendQueued;  // sent after the heartbeat
};

DomeBodyLinkActions domeBodyLinkStep(DomeBodyLinkState& s, const DomeBodyLinkInputs& in);

// True while a serial #PAHB came within kDomeBodyLinkTimeoutMs.
bool domeBodyLinkSerialFresh(const DomeBodyLinkState& s, uint32_t nowMs);

// Whether a line counts as from the linked body. Only the entrance and its
// sender decide it, never the line's text:
//   - the slip ring, while serialFresh;
//   - UDP or /api/cmd whose sender is the #PAID address or the manual body IP,
//     which the slip ring going quiet does not change;
//   - never USB, the last UDP sender or an mDNS answer: those are only where
//     heartbeats go. A sender of 0 is one the dome could not name.
bool domeLineFromBody(DomeLineSource source, uint32_t senderIp, bool serialFresh, uint32_t paidBodyIp,
                      uint32_t manualBodyIp);

// The heartbeat's w: in station mode it follows lastError (none is ok,
// wrong_password auth, not_found nf, no_address noip, any other err); hosting
// is ap, recovery rec.
DomeLinkWifi domeLinkWifiWordOf(DomeWifiPosture posture, DomeWifiError lastError);

// The heartbeat line, without its CR. ip is left out while ownIp is 0.
size_t domeBodyLinkHeartbeat(char* out, size_t outSize, const char* version, DomeWifiPosture posture,
                             DomeWifiError lastError, uint32_t ownIp);

// What GET /api/status carries as link.* and cmd.*: fixed counters, nothing
// per line.
struct DomeLinkStatus {
    DomeLinkTransport transport;
    uint32_t bodyIp;                    // the UDP peer; 0 is none
    char bodyHost[kDomeLinkHostMax + 1];  // from #PAID; host-name characters only
    DomeLinkPeerSource peerSource;
    uint32_t hbRxSerial;
    uint32_t hbRxUdp;
    uint32_t rxOverflow;      // lines dropped as too long, every entrance
    uint32_t rxUnrecognised;  // lines no row takes, every entrance
    uint32_t mdnsLookupFails;
    uint32_t cmdBadLine;      // POST /api/cmd answered too long or bad value
    uint32_t txDropped;       // domeLinkSend() lines dropped: link disconnected, or its queue full
    uint32_t shareReceived;   // WiFi shares from the body stored
    uint32_t shareDropped;    // WiFi shares from the body dropped
    // Moves with the transport, the peer and the body's address, never with a
    // counter: the event stream sends a status on it.
    uint32_t changes;
};
