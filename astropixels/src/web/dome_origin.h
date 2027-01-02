// =============================================================================
// astropixels/src/web/dome_origin.h
//
// The Origin rule (ADR 0072): which origins the dome lets act, and which it
// lets read its answers.
//
// A browser sends a simple POST - a form or a multipart upload, no custom
// headers - before any cross-origin check, so a page on another site can make
// a builder's browser post to the dome, and only the dome can refuse it.
// Browsers send Origin on every POST, so:
//
//   - a POST whose Origin is present and is not allowed answers 403 before it
//     acts, and is counted in web.originRefused;
//   - a POST with no Origin acts: tools, curl and the body's own HTTPClient
//     send none.
//
// The allowed origins are the dome's own - http://<its current IP>,
// http://astropixelsplus.local and http://192.168.4.1 - and the linked body's,
// from the one definition of "from the linked body": http://<body IP> and
// http://<body host>.local from the #PAID heard on the slip ring, and
// http://<body IP> set on the dome's WiFi page. Nothing else: not a UDP
// heartbeat's sender, not an mDNS answer, and never the request's Host header,
// which a DNS-rebinding page controls and which names the dome on exactly the
// request this rule exists to refuse.
//
// Every answer to an allowed origin carries Access-Control-Allow-Origin with
// that origin, the request's own bytes, and Vary: Origin, so the body's pages
// can read it, refusals and errors included. Never `*`. A foreign GET is
// answered as before, without them. CORS itself protects nothing here - the
// 403 does - and every call the body's pages make is a simple request, so the
// dome answers no OPTIONS.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "dome_link_lines.h"
#include "web_request.h"

// The longest Origin the rule reads. A longer one is not allowed, whatever it
// starts with; the longest allowed, http://<a 32-character host>.local, is 45.
constexpr size_t kDomeOriginMax = 64;

// Everything the rule compares against, read in one pass before a request is
// judged (routes.cpp domeOriginsRead()).
struct DomeOrigins {
    uint32_t ownIp;                           // the dome's address now; 0 while it has none
    uint32_t paidBodyIp;                      // from the #PAID heard on the slip ring; 0 before one
    char paidBodyHost[kDomeLinkHostMax + 1];  // from the same #PAID; "" when it named none
    uint32_t manualBodyIp;                    // set on the dome's WiFi page; 0 when none
};

enum class DomeOriginKind : uint8_t {
    kAbsent,      // no Origin: acts, answered without the headers
    kOwn,         // one of the dome's own origins
    kLinkedBody,  // one of the linked body's
    kForeign,     // anything else: a POST is refused, a GET answered without the headers
};

// The one decision. origin is the header's value; null or empty is absent.
// The scheme is http:// exactly, with no port and no path, as a browser
// writes an origin; a host name is compared without regard to case, and an
// address as the dome writes one (no leading zeros).
DomeOriginKind domeOriginJudge(const char* origin, const DomeOrigins& origins);

// Judges the request's Origin. An Origin longer than kDomeOriginMax is
// foreign. Stages and sends nothing: for an upload's chunk phase, which has no
// answer to stage for.
DomeOriginKind domeOriginJudgeRequest(WebRequest& req, const DomeOrigins& origins);

// Judges the request's Origin and, for an allowed one, stages
// Access-Control-Allow-Origin and Vary: Origin for the answer that follows.
// Sends nothing.
DomeOriginKind domeOriginAdmit(WebRequest& req, const DomeOrigins& origins);

// Answers a GET, or any request that acts on nothing: the headers, then
// answer(req). Every dome route that is not a POST is registered through this.
void domeGetAnswered(WebRequest& req, const DomeOrigins& origins, WebRequestHandler answer);

// Runs act(req), with the headers, when the Origin may act; otherwise answers
// 403 through domeOriginRefuse() and does not run it. Every dome POST route is
// registered through this.
void domePostGuarded(WebRequest& req, const DomeOrigins& origins, WebRequestHandler act);

// The refusal: 403 with `blocked` / `not from the body`, counted once.
void domeOriginRefuse(WebRequest& req);

// POSTs refused by the rule since boot: web.originRefused. Any task.
uint32_t domeOriginRefusedCount();

// The firmware upload's verdict, carried from its first chunk to its
// completion (routes.cpp). The Origin is judged at the first chunk, before any
// byte reaches the flash, and the completion answers by that verdict: the list
// of origins may change mid-upload (a new #PAID), and an image already written
// must not be answered 403 and left un-restarted. A completion judges by
// itself only when no chunk of its own reached it. An upload cut off before
// its final chunk never reaches its completion, so its verdict is not one the
// next request may use. Web server task only.
struct DomeUploadGate {
    bool firstSeen;  // this upload's first chunk was judged
    bool finalSeen;  // and its final chunk arrived
    bool refused;    // the first chunk's Origin was foreign
    bool busy;       // the update refused it at the first chunk
};

struct DomeUploadVerdict {
    bool refused;
    bool busy;
};

// Every chunk. Index 0 starts the gate again with that chunk's verdicts;
// refused and busy are read only then.
void domeUploadGateChunk(DomeUploadGate& gate, size_t index, bool final, bool refused, bool busy);

// The completion: the first chunk's verdict when the upload's chunks ran to
// the final one, otherwise foreignNow and never busy. Leaves the gate clear.
DomeUploadVerdict domeUploadGateDone(DomeUploadGate& gate, bool foreignNow);
