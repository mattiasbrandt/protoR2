// =============================================================================
// astropixels/src/web/dome_origin.cpp
//
// The Origin rule (dome_origin.h).
// =============================================================================

#include "dome_origin.h"

#include <atomic>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "dome_result.h"

namespace {

// The dome's own access point address, and its own name.
constexpr uint32_t kDomeApIp = 192u << 24 | 168u << 16 | 4u << 8 | 1u;
constexpr char kDomeOwnHost[] = "astropixelsplus";

constexpr char kHttpPrefix[] = "http://";
constexpr size_t kHttpPrefixLength = sizeof(kHttpPrefix) - 1;
constexpr char kLocalSuffix[] = ".local";
constexpr size_t kLocalSuffixLength = sizeof(kLocalSuffix) - 1;

// Written by the web server task, read by the status on any task.
std::atomic<uint32_t> s_refused{0};

// authority is the address as the dome writes one, exactly.
bool isAddress(const char* authority, uint32_t ip) {
    if (ip == 0) {
        return false;
    }
    char text[kDomeLinkIpTextMax];
    return domeLinkIpFormat(ip, text, sizeof(text)) > 0 && strcmp(authority, text) == 0;
}

// authority is <host>.local, the host compared without regard to case: a
// browser writes an origin's host in lower case, and the #PAID's host may not
// be. An empty host names nothing.
bool isLocalName(const char* authority, const char* host) {
    const size_t hostLength = strlen(host);
    return hostLength > 0 && strlen(authority) == hostLength + kLocalSuffixLength &&
           strncasecmp(authority, host, hostLength) == 0 &&
           strcasecmp(authority + hostLength, kLocalSuffix) == 0;
}

}  // namespace

DomeOriginKind domeOriginJudge(const char* origin, const DomeOrigins& origins) {
    if (origin == nullptr || origin[0] == '\0') {
        return DomeOriginKind::kAbsent;
    }
    if (strncmp(origin, kHttpPrefix, kHttpPrefixLength) != 0) {
        return DomeOriginKind::kForeign;
    }
    // Everything after the scheme must be a whole address or name: a port, a
    // path or anything longer makes it another origin, so each comparison
    // below is exact.
    const char* authority = origin + kHttpPrefixLength;
    if (isAddress(authority, origins.ownIp) || isAddress(authority, kDomeApIp) ||
        isLocalName(authority, kDomeOwnHost)) {
        return DomeOriginKind::kOwn;
    }
    if (isAddress(authority, origins.paidBodyIp) || isAddress(authority, origins.manualBodyIp) ||
        isLocalName(authority, origins.paidBodyHost)) {
        return DomeOriginKind::kLinkedBody;
    }
    return DomeOriginKind::kForeign;
}

namespace {

// origin holds the request's Origin, kDomeOriginMax + 1 bytes.
DomeOriginKind judgeRequest(WebRequest& req, const DomeOrigins& origins, char* origin) {
    if (!req.header("Origin", origin, kDomeOriginMax + 1)) {
        return DomeOriginKind::kAbsent;
    }
    if (origin[0] == '\0') {
        // Present but longer than any allowed origin: header() leaves out
        // empty rather than a prefix, so it can never match on its first
        // characters. (An Origin sent empty reads as absent on both backends,
        // and absent is allowed.)
        return DomeOriginKind::kForeign;
    }
    return domeOriginJudge(origin, origins);
}

}  // namespace

DomeOriginKind domeOriginJudgeRequest(WebRequest& req, const DomeOrigins& origins) {
    char origin[kDomeOriginMax + 1] = {};
    return judgeRequest(req, origins, origin);
}

DomeOriginKind domeOriginAdmit(WebRequest& req, const DomeOrigins& origins) {
    char origin[kDomeOriginMax + 1] = {};
    const DomeOriginKind kind = judgeRequest(req, origins, origin);
    if (kind == DomeOriginKind::kOwn || kind == DomeOriginKind::kLinkedBody) {
        // The request's own bytes, which the browser compares exactly.
        req.addHeader("Access-Control-Allow-Origin", origin);
        req.addHeader("Vary", "Origin");
    }
    return kind;
}

void domeGetAnswered(WebRequest& req, const DomeOrigins& origins, WebRequestHandler answer) {
    domeOriginAdmit(req, origins);
    answer(req);
}

void domePostGuarded(WebRequest& req, const DomeOrigins& origins, WebRequestHandler act) {
    if (domeOriginAdmit(req, origins) == DomeOriginKind::kForeign) {
        domeOriginRefuse(req);
        return;
    }
    act(req);
}

void domeOriginRefuse(WebRequest& req) {
    s_refused.fetch_add(1, std::memory_order_relaxed);
    char body[kDomeResultJsonMax];
    domeResultFormat(body, sizeof(body), DomeResult::kBlocked, DomeWhy::kNotFromBody);
    req.send(403, "application/json", body);
}

uint32_t domeOriginRefusedCount() {
    return s_refused.load(std::memory_order_relaxed);
}

void domeUploadGateChunk(DomeUploadGate& gate, size_t index, bool final, bool refused, bool busy) {
    if (index == 0) {
        gate = {true, false, refused, busy};
    }
    if (final) {
        gate.finalSeen = true;
    }
}

DomeUploadVerdict domeUploadGateDone(DomeUploadGate& gate, bool foreignNow) {
    const bool chunked = gate.firstSeen && gate.finalSeen;
    const DomeUploadVerdict verdict = chunked ? DomeUploadVerdict{gate.refused, gate.busy}
                                              : DomeUploadVerdict{foreignNow, false};
    gate = {};
    return verdict;
}
