// =============================================================================
// astropixels/src/link/cmd_route.cpp
//
// POST /api/cmd (cmd_route.h).
// =============================================================================

#include "cmd_route.h"

#include <string.h>

#include "../web/dome_web.h"

namespace {

void refuse(WebRequest& req, const DomeCmdPort& port, DomeResult result) {
    port.badLine();
    domeReply(req, result);
}

}  // namespace

void domeCmdPost(WebRequest& req, const DomeCmdPort& port) {
    // Borrowed, not copied: a copy into a buffer would cut an overlong value
    // and judge what is left. The whole value is judged, and only a line that
    // passes is copied.
    const char* raw = req.paramRef("cmd");
    if (raw == nullptr) {
        refuse(req, port, DomeResult::kBadValue);
        return;
    }
    size_t len = strlen(raw);
    while (len > 0 && (raw[len - 1] == '\r' || raw[len - 1] == '\n')) {
        len--;
    }
    if (len == 0 || memchr(raw, '\r', len) != nullptr || memchr(raw, '\n', len) != nullptr) {
        refuse(req, port, DomeResult::kBadValue);
        return;
    }
    if (len > kDomeLinkLineMax) {
        refuse(req, port, DomeResult::kTooLong);
        return;
    }
    char line[kDomeLinkLineMax + 1];
    memcpy(line, raw, len);
    line[len] = '\0';
    uint32_t senderIp = 0;
    if (!req.remoteIpV4(&senderIp)) {
        senderIp = 0;
    }
    const DomeLineAnswer answer = port.submit(line, senderIp);
    // A #PAWF line is refused here (it needs the slip ring), but no copy of
    // one is kept either: the copy goes, whatever the line was. The request's
    // own buffer is the web server's, and is not this route's to wipe.
    domeWipe(line, sizeof(line));
    domeReply(req, answer.result, answer.why);
}
