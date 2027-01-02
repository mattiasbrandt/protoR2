// =============================================================================
// astropixels/src/link/wifi_share.h
//
// The dome's half of the WiFi share (ADR 0072 point 13), pure: the #PAWF
// lines (include/dome_link_lines.h) the body sends on the builder's press,
// assembled in one fixed buffer. The line table's #PAWF row
// (line_table.cpp) hands each line here, only from the slip ring's linked
// body; the link task takes a whole share to the network task, which stores
// it as the station network and joins it, and answers #APWF,ok, or #APWF,bad
// for a share dropped here.
//
// A share starts at its first line, and any first line starts it again. It is
// dropped on a gap of more than kDomeWifiShareGapMs, a line out of its place
// or with another count, a part too long, a byte a name cannot hold, or a
// wrong CRC; a dropped share is wiped at once and answered, and the lines of it
// still to come are ignored, except its end line: an end line with no share in
// progress is always answered bad. So every share ends in an answer - one whose
// first line never came, too - and a share dropped mid-way may be answered a
// second time at its end, which the body ignores once it stopped sending
// (include/dome_wifi_share.h); a second answer also stands in for a first one
// lost on the wire. Nothing here logs: the link
// task logs only "WiFi settings received from the body" or "... dropped".
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "../net/wifi_rules.h"
#include "dome_link_lines.h"

constexpr uint32_t kDomeWifiShareGapMs = 5000;
static_assert(kDomeLinkShareSsidMax == kDomeSsidMax && kDomeLinkSharePasswordMax == kDomePasswordMax,
              "a share holds exactly what the dome's network settings hold");

struct DomeWifiShareAssembly {
    bool active;
    uint8_t count;  // the share's lines, the end line included
    uint8_t next;   // the line expected next, 1-based
    uint8_t ssidLen;
    uint8_t passwordLen;
    uint32_t lastMs;
    char ssid[kDomeLinkShareSsidMax + 1];
    char password[kDomeLinkSharePasswordMax + 1];
};

enum class DomeWifiShareStep : uint8_t {
    kPart,      // taken; more to come
    kComplete,  // the whole share is in the assembly, for the network task
    kDropped,   // dropped and wiped: answer #APWF,bad
    kIgnored,   // a line of no share in progress - the rest of one dropped
                // already, or a stray - taken and not answered
};

// One #PAWF line from the slip ring's linked body.
DomeWifiShareStep domeWifiShareTake(DomeWifiShareAssembly& share, const char* line, uint32_t nowMs);

// The link pass: true when a share in progress has waited more than
// kDomeWifiShareGapMs for its next line, and was dropped and wiped.
bool domeWifiShareExpire(DomeWifiShareAssembly& share, uint32_t nowMs);

// A complete share as the save it is: the station, its name and its password
// (an open network's is empty). The caller wipes out after the save.
void domeWifiShareChangeOf(const DomeWifiShareAssembly& share, DomeNetChange* out);

// Clears every byte of the assembly.
void domeWifiShareAssemblyWipe(DomeWifiShareAssembly& share);
