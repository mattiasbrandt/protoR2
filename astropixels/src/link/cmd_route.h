// =============================================================================
// astropixels/src/link/cmd_route.h
//
// POST /api/cmd, form field `cmd`: one MarcDuino line, for outside
// controllers and tools and for the body over WiFi (ADR 0072 point 8), over
// the WebRequest seam so env:native drives it as it runs.
//
// Every answer is status 200 in the shared table (include/dome_result.h): the
// body counts anything but 2xx as a failed send. `unknown` for a line no row
// takes, `too long` over 63 characters, `bad value` for an empty line or one
// with a line end inside it. The body sends its queued lines with their CR,
// which ends the line. The answer is the row's own, in the 250 ms the body
// waits: a row never blocks (line_table.h).
//
// The route reaches the link through DomeCmdPort: routes.cpp passes the
// device's, a test its own. The Origin rule is the caller's.
// =============================================================================
#pragma once

#include <stdint.h>

#include "line_table.h"
#include "web_request.h"

struct DomeCmdPort {
    // The request's sender address, for "from the linked body"; 0 when it is
    // not known.
    uint32_t (*senderIp)(WebRequest& req);
    // Hands the line on (line_table.h) and counts what the link counts.
    DomeLineAnswer (*submit)(const char* line, uint32_t senderIp);
    // A line answered too long or bad value: cmd.badLine.
    void (*badLine)();
};

void domeCmdPost(WebRequest& req, const DomeCmdPort& port);
