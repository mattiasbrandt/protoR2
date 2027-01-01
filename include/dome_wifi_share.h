// =============================================================================
// include/dome_wifi_share.h
//
// The body's half of the WiFi share (ADR 0072 point 13): on the builder's
// press, the body sends the WiFi name and password of the network it is on to
// a protoR2astropixels dome, over the slip ring only, as the #PAWF lines of
// include/dome_link_lines.h, and the dome answers #APWF,ok or #APWF,bad.
//
//   - POST /api/dome/wifi-share and the Console's dome.action.share-wifi both
//     press through domeWifiSharePress() (src/web/api_dome.cpp), which asks
//     domeWifiShareRefusal() and, when nothing refuses, sets a one-shot
//     request for DomeLinkTask.
//   - DomeLinkTask starts the share and writes one line a pass, in the place of
//     the pass's one queued command (the Arbiter's send order), through
//     domeUartWrite(), never through domeTxQueue: the queue's log lines print
//     what they carry. Each line is built from the settings read afresh into a
//     frame that is wiped before it returns, so no credential outlives the
//     line it went out in.
//   - The dome's answer sets the outcome (include/dome_link_rx.h).
//
// The body shares only on the builder's press, never again by itself. The one
// log line of a share is "WiFi settings sent to the Dome Controller".
//
// The state is plain data: DomeLinkTask owns one and publishes a copy.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "dome_link_transport.h"

enum class DomeWifiShareState : uint8_t {
    kIdle,     // no share this boot
    kSending,  // lines still to go
    kSent,     // every line went, waiting for the dome's answer
    kOk,       // the dome stored the settings
    kBad,      // the dome dropped the share, or it could not be sent
};

struct DomeWifiShare {
    DomeWifiShareState state;
    uint8_t nextLine;  // 1-based, while sending
    uint32_t atMs;     // when the state last changed
};

// Why POST /api/dome/wifi-share refuses. kNone: it may start.
enum class DomeWifiShareRefusal : uint8_t {
    kNone,
    kDomeDoesNotTakeIt,  // not a protoR2astropixels dome, or not heard lately
    kNotOnSlipRing,      // the link is not on the slip ring
    kNoNetwork,          // the body is not provisioned, or is in recovery
    kSharing,            // a share is still being sent
};

DomeWifiShareRefusal domeWifiShareRefusal(bool domeTakesShare, DomeLinkTransport transport, bool provisioned,
                                          bool recovery, const DomeWifiShare& share);

// The route's answer for a refusal; nullptr for kNone.
const char* domeWifiShareRefusalText(DomeWifiShareRefusal refusal);

// DomeLinkTask, on the request: the share starts again from its first line.
void domeWifiShareStart(DomeWifiShare& share, uint32_t nowMs);

// True while a line waits to be sent.
bool domeWifiShareLineDue(const DomeWifiShare& share);

// Writes the next line of the share into out, from the network the body is
// on now (configCacheReadActiveWifi()), and moves on. Returns its length; 0
// when the settings hold no share, which gives the share up as bad. After the
// last line it logs the share's one line. The caller wipes out once the line
// is on the wire.
size_t domeWifiShareNextLine(DomeWifiShare& share, char* out, size_t outSize, uint32_t nowMs);

// Clears a buffer that held a share line or a credential, in a way the
// compiler keeps.
void domeWifiShareWipe(void* buffer, size_t size);

// The share could not go on, and why, for its one log line: the link left the
// slip ring, or the dome no longer takes a share.
void domeWifiShareGiveUp(DomeWifiShare& share, uint32_t nowMs, const char* why);

// The dome's #APWF answer. ok only once every line went; bad also while lines
// are still going, since the dome drops a share at its first bad line and the
// lines after it are not worth sending.
void domeWifiShareAnswer(DomeWifiShare& share, bool ok, uint32_t nowMs);

// dome_link.wifiShare: idle, sent (while sending and waiting), ok or bad, and
// how long ago it became that; no age while idle.
struct DomeWifiShareView {
    const char* word;
    bool hasAge;
    uint32_t ageMs;
};

void domeWifiShareViewOf(const DomeWifiShare& share, uint32_t nowMs, DomeWifiShareView* out);
