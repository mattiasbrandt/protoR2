// =============================================================================
// include/dome_peer.h
//
// What the body knows of the dome (ADR 0072 point 16): the firmware, version,
// WiFi word and address the dome's heartbeat carries, and how fresh they are.
// The one body reader of the heartbeat's fw. Callers ask what the dome can do,
// never which product it is: a later slice adds a question here, never a
// product check of its own. With AstroPixelsPlus in the dome - a bare #APHB -
// every answer is no, so the body keeps today's behaviour in everything.
//
// Only the dome can describe the dome. The body takes a heartbeat by UDP from
// any sender as a sign of life (src/tasks/dome_link.cpp), but the facts come
// only from the slip ring, or, on a droid that has never heard the dome there
// this boot, only from the peer address the body itself found or was given.
// The address then published is that one, not the one the line names.
//
// Pure: no Arduino, no FreeRTOS. DomeLinkTask owns one and publishes a copy.
// =============================================================================
#pragma once

#include <stdint.h>

#include "dome_link_lines.h"

// A heartbeat's facts last this long (the Arbiter's heartbeat timeout).
constexpr uint32_t kDomePeerFreshMs = 5000;

// The new link lines a dome may take. Slices 4b, 17a and 19a add theirs.
enum class DomePeerLine : uint8_t {
    kPaId,       // #PAID, the body's address and name
    kWifiShare,  // #PAWF, the body's WiFi settings
};

// Where a heartbeat came in.
enum class DomePeerSource : uint8_t { kUart, kUdp };

struct DomePeer {
    bool seen;        // facts taken at least once this boot
    bool uartSeen;    // a heartbeat came on the slip ring this boot
    uint32_t lastMs;  // the last heartbeat whose facts were taken
    bool lastByUart;  // and it came on the slip ring
    char fw[kDomeLinkFwMax + 1];
    char version[kDomeLinkVersionMax + 1];
    DomeLinkWifi wifi;
    uint32_t address;  // 0 is none
    uint32_t addressAtMs;
};

// Takes a dome heartbeat's facts, when its way in may give them. True when
// they were taken. A heartbeat the reader cannot read is taken as a bare one.
// foundPeerIp is the address the body found or was given for the dome; 0 is
// none.
bool domePeerHeartbeat(DomePeer& peer, const char* line, DomePeerSource source, uint32_t senderIp,
                       uint32_t foundPeerIp, uint32_t nowMs);

// True while facts came within kDomePeerFreshMs.
bool domePeerFresh(const DomePeer& peer, uint32_t nowMs);

// Whether the dome takes a new link line of this kind now. Both kinds today
// go only on the slip ring, so they are taken only while the fresh facts came
// by the slip ring: facts from the found peer by UDP serve sections, but they
// say nothing of the dome, if any, on the slip ring.
bool domePeerTakesLine(const DomePeer& peer, DomePeerLine kind, uint32_t nowMs);

// Whether the dome serves its web sections to the body's page now.
bool domePeerServesSections(const DomePeer& peer, uint32_t nowMs);

// What /api/status dome_link shows.
struct DomePeerView {
    bool seen;
    const char* firmware;  // "protor2astropixels", "unknown" for a bare heartbeat; nullptr when not seen
    bool servesSections;
    char version[kDomeLinkVersionMax + 1];
    DomeLinkWifi wifi;
    bool addressKnown;
    uint32_t address;
    uint32_t addressAgeMs;
};

void domePeerViewOf(const DomePeer& peer, uint32_t nowMs, DomePeerView* out);
