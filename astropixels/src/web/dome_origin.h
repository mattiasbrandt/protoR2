// =============================================================================
// astropixels/src/web/dome_origin.h
//
// The Origin rule for every POST the dome acts on (ADR 0072).
//
// A browser sends a simple POST - a form or a multipart upload, no custom
// headers - before any cross-origin check, so a page on another site can make
// a builder's browser post to the dome, and only the dome can refuse it.
// Browsers send Origin on every POST, so:
//
//   - a POST whose Origin is present and is not one of the dome's own origins
//     answers 403 before it acts;
//   - a POST with no Origin acts: tools and curl send none.
//
// The dome's own origins are http://<its current IP>, http://astropixelsplus.local
// and http://192.168.4.1. The request's Host header is never compared: a
// DNS-rebinding page controls it, and it names the dome on exactly the request
// this rule exists to refuse. Later changes add the body's origins.
// =============================================================================
#pragma once

#include <stddef.h>

#include "web_request.h"

// The longest Origin the rule reads. A longer one is not one of the dome's own
// origins, whatever it starts with.
constexpr size_t kDomeOriginMax = 64;

// True when origin is absent (null or empty) or is one of the dome's own
// origins. currentIp is the dome's address as dotted text; null or empty when
// it has none.
bool domeOriginAllowed(const char* origin, const char* currentIp);

// The rule applied to a request: true when it may act. Reads the Origin header
// and decides; sends nothing.
bool domeRequestOriginAllowed(WebRequest& req, const char* currentIp);

// Runs act(req) when the request's Origin is allowed; otherwise answers 403
// and does not run it. Every dome POST route is registered through this.
void domePostGuarded(WebRequest& req, const char* currentIp, WebRequestHandler act);
