// =============================================================================
// astropixels/src/link/line_table.h
//
// The hand-off of every line that reaches the dome - slip ring, UDP, USB and
// POST /api/cmd - as a small table of row handlers. A line goes to the row
// whose head is the line's whole head (include/dome_link_lines.h
// domeLinkHeadIs()); a line no row takes answers `unknown`.
//
// This file registers the link's own rows: #PAHB, #PAID and #PAWF. Later
// slices add their rows to kDomeLineRows (the light rows, then the whole
// command table), without moving these.
//
// Where a handler runs: on the task that handed the line in, the link task for
// the slip ring, UDP and USB, a web server task for POST /api/cmd, which needs
// the row's answer before it replies and answers within 250 ms. So a handler
// never blocks and never touches a part: it reads, or it puts a request in the
// owner loop's queue and answers from whether that queue took it. What the
// link's own rows change, they write into DomeLineEffects for the link task to
// apply, and they change it only for a line from the slip ring or UDP, which
// only the link task hands in. The #PAWF row is the one that also writes its
// own state: the WiFi share's assembly in DomeLineContext::share, the link
// task's, which only a slip-ring line reaches.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "dome_result.h"
#include "link_rules.h"
#include "wifi_share.h"

struct DomeLineAnswer {
    DomeResult result;
    DomeWhy why;
};

// What the link's rows found, for the link task to apply.
struct DomeLineEffects {
    bool serialHb;         // a #PAHB on the slip ring
    bool udpHb;            // a #PAHB by UDP
    uint32_t udpSenderIp;  // and its sender
    bool bodyAddress;      // a #PAID from the linked body
    uint32_t bodyIp;
    char bodyHost[kDomeLinkHostMax + 1];
    bool shareComplete;    // a whole WiFi share is in DomeLineContext::share
    bool shareDropped;     // a WiFi share was dropped: answer #APWF,bad
    bool wipeLine;         // the line was a #PAWF: wipe every copy of it
};

struct DomeLineContext {
    DomeLineSource source;
    bool fromBody;         // domeLineFromBody(), decided before the hand-off
    uint32_t senderIp;     // UDP and /api/cmd; 0 where there is none, or it is not known
    DomeLineEffects* effects;
    uint32_t nowMs;
    // The WiFi share's assembly, the link task's; null for POST /api/cmd,
    // which can never carry a share.
    DomeWifiShareAssembly* share;
};

using DomeLineRowHandler = DomeLineAnswer (*)(const DomeLineContext& ctx, const char* line);

struct DomeLineRow {
    const char* head;
    DomeLineRowHandler handler;
};

extern const DomeLineRow kDomeLineRows[];
extern const size_t kDomeLineRowCount;

// The row for line's head runs; `unknown` when no row takes it.
DomeLineAnswer domeLineDispatch(const DomeLineRow* rows, size_t count, const DomeLineContext& ctx, const char* line);
