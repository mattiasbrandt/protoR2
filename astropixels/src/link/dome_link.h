// =============================================================================
// astropixels/src/link/dome_link.h
//
// protoR2link on the device, over the pure rules in link_rules.h: one link
// task ("DomeLink") reads the slip ring (Serial2), UDP 4901 and USB (UART0),
// hands every line to the line table (line_table.h), runs the link step and
// sends the heartbeats and the dome's own lines (domeLinkSend()). POST
// /api/cmd hands its lines in from a web server task through
// domeLinkSubmitFromWeb().
//
// The body's WiFi share (wifi_share.h) is assembled here from the slip ring,
// handed whole to the network task to store, and answered #APWF,ok or
// #APWF,bad. Every copy of a #PAWF line this task holds - the reader's line,
// the UDP packet, the assembly, the save's change - is wiped once it has been
// used. The UART driver's receive ring is the framework's and is not wiped.
//
// The link never blocks: the mDNS lookups that find the body run on the
// network task (dome_net.h), so nothing delays the answer to the body's #PAHB.
// Losing the link moves nothing and restarts nothing (ADR 0032).
// =============================================================================
#pragma once

#include <stdint.h>

#include "line_table.h"
#include "link_rules.h"

// Not measured yet. On this stack: the step, a heartbeat line and a network
// view (about 300 B of locals), one line's hand-off to its row, lwIP's
// recvfrom() and sendto(), HardwareSerial reads and writes, and the log's
// out-of-line call. GET /api/health/detail reports the free stack of every
// dome task, this one included (#640), and this figure is to be set from it.
constexpr uint32_t kDomeLinkTaskStackBytes = 4096;

// setup(), after domeNetworkBegin(): opens the slip ring and starts the task.
void domeLinkBegin();

// GET /api/status's link and cmd keys. Any task.
void domeLinkStatusRead(DomeLinkStatus* out);

// The body's address and name from the last #PAID heard on the slip ring,
// read together; 0 and "" before one. The Origin rule's source for the linked
// body (astropixels/src/web/dome_origin.h): never the UDP peer, which a
// heartbeat's sender can set. Any task.
void domeLinkPaidAddressRead(uint32_t* ip, char (&host)[kDomeLinkHostMax + 1]);

// A POST /api/cmd line, from a web server task: decides "from the linked
// body" from senderIp (0 when it is not known), hands it to the table and
// counts it. Never blocks.
DomeLineAnswer domeLinkSubmitFromWeb(const char* line, uint32_t senderIp);

// A POST /api/cmd line answered too long or bad value.
void domeLinkCountBadCmd();

// The one way the dome sends a line of its own to the body: #APWF here, and
// the stop, panel, sleep, wake and cue lines of later slices, none of which
// adds a send path of its own. Queued for the link task, which sends one a
// pass on the shown transport - the slip ring while uart, UDP to the body
// peer while wifi - and drops it while disconnected. A drop, a full queue or
// a line longer than a link line is counted in link.txDropped. Any task;
// never blocks.
bool domeLinkSend(const char* line);
