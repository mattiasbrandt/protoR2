// =============================================================================
// include/dome_link_rx.h
//
// The dome's own protoR2link lines, as the body takes them: the heartbeat
// #APHB, the dome's Stop #APST, and the WiFi share's answer #APWF. DomeLinkTask
// (src/tasks/dome_link.cpp parseDomeRxLine()) hands every line from the dome
// here first; a line this takes is handled, so it is never counted rx_unknown
// nor logged as a line the body does not know. Every other line goes on to the
// moods, the cues and the Marcduino parser as before.
//
//   - #APHB: any line whose first five characters are #APHB is a heartbeat, as
//     it always was, and counted as a sign of life whoever sent it. Its facts
//     go to the dome peer module (include/dome_peer.h), which decides whether
//     this way in may give them.
//   - #APST: the same non-latching stop as POST /api/seq/stop
//     (sequenceStopRequest()). It ends a running body sequence, and moves,
//     starts or closes nothing. A host on the LAN could send it by UDP; it can
//     only stop a sequence, which POST /api/seq/stop already lets it do.
//   - #APWF,ok and #APWF,bad: the share's outcome, taken from the slip ring
//     only, where the share went.
//
// Plain data in and out; DomeLinkTask owns the state it passes.
// =============================================================================
#pragma once

#include <stdint.h>

#include "dome_peer.h"
#include "dome_wifi_share.h"

struct DomeLinkRx {
    DomePeer* peer;
    DomeWifiShare* share;
    DomePeerSource source;
    uint32_t senderIp;     // UDP; 0 on the slip ring
    uint32_t foundPeerIp;  // the dome address the body found or was given; 0 is none
    uint32_t nowMs;
};

// True when line is one of the dome's own link lines, handled here. *heartbeat
// says it was a heartbeat.
bool domeLinkRxLine(const DomeLinkRx& rx, const char* line, bool* heartbeat);
