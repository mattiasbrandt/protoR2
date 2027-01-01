// =============================================================================
// astropixels/src/web/dome_origin.cpp
//
// The Origin rule (dome_origin.h).
// =============================================================================

#include "dome_origin.h"

#include <stdio.h>
#include <string.h>

#include "dome_result.h"

namespace {

constexpr const char* kDomeFixedOrigins[] = {
    "http://astropixelsplus.local",
    "http://192.168.4.1",
};

constexpr char kHttpPrefix[] = "http://";
constexpr size_t kHttpPrefixLength = sizeof(kHttpPrefix) - 1;

}  // namespace

bool domeOriginAllowed(const char* origin, const char* currentIp) {
    if (origin == nullptr || origin[0] == '\0') {
        return true;
    }
    for (const char* own : kDomeFixedOrigins) {
        if (strcmp(origin, own) == 0) {
            return true;
        }
    }
    return currentIp != nullptr && currentIp[0] != '\0' &&
           strncmp(origin, kHttpPrefix, kHttpPrefixLength) == 0 &&
           strcmp(origin + kHttpPrefixLength, currentIp) == 0;
}

bool domeRequestOriginAllowed(WebRequest& req, const char* currentIp) {
    char origin[kDomeOriginMax + 1] = {};
    if (!req.header("Origin", origin, sizeof(origin))) {
        return true;
    }
    if (origin[0] == '\0') {
        // Present but longer than any of the dome's own origins: header()
        // leaves out empty rather than a prefix, so it can never match on its
        // first characters. (An Origin sent empty reads as absent on both
        // backends, and absent is allowed.)
        return false;
    }
    return domeOriginAllowed(origin, currentIp);
}

void domePostGuarded(WebRequest& req, const char* currentIp, WebRequestHandler act) {
    if (!domeRequestOriginAllowed(req, currentIp)) {
        char body[kDomeResultJsonMax];
        domeResultFormat(body, sizeof(body), DomeResult::kBlocked, DomeWhy::kNotFromBody);
        req.send(403, "application/json", body);
        return;
    }
    act(req);
}
