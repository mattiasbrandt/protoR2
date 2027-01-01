// =============================================================================
// astropixels/src/link/dome_link.h
//
// protoR2link on the device, over the pure rules in link_rules.h: one link
// task ("DomeLink") reads the slip ring (Serial2), UDP 4901 and USB (UART0),
// hands every line to the line table (line_table.h), runs the link step and
// sends the heartbeats. POST /api/cmd hands its lines in from a web server
// task through domeLinkSubmitFromWeb().
//
// The link never blocks: the mDNS lookups that find the body run on the
// network task (dome_net.h), so nothing delays the answer to the body's #PAHB.
// Losing the link moves nothing and restarts nothing (ADR 0032).
// =============================================================================
#pragma once

#include <stdint.h>

#include "line_table.h"
#include "link_rules.h"

// setup(), after domeNetworkBegin(): opens the slip ring and starts the task.
void domeLinkBegin();

// GET /api/status's link and cmd keys. Any task.
void domeLinkStatusRead(DomeLinkStatus* out);

// A POST /api/cmd line, from a web server task: decides "from the linked
// body" from senderIp (0 when it is not known), hands it to the table and
// counts it. Never blocks.
DomeLineAnswer domeLinkSubmitFromWeb(const char* line, uint32_t senderIp);

// A POST /api/cmd line answered too long or bad value.
void domeLinkCountBadCmd();
