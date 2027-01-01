// =============================================================================
// astropixels/src/link/cmd_route.cpp
//
// POST /api/cmd (cmd_route.h).
// =============================================================================

#include "cmd_route.h"

#include <string.h>

#include "../web/dome_web.h"

namespace {

// The longest line, the CR and LF a sender may end it with, one character
// over, and the terminator: an overlong value reaches the check as overlong,
// never as a valid cut one.
constexpr size_t kCmdFieldBytes = kDomeLinkLineMax + 2 + 1 + 1;

void refuse(WebRequest& req, const DomeCmdPort& port, DomeResult result) {
    port.badLine();
    domeReply(req, result);
}

}  // namespace

void domeCmdPost(WebRequest& req, const DomeCmdPort& port) {
    char line[kCmdFieldBytes] = {};
    if (!req.param("cmd", line, sizeof(line))) {
        refuse(req, port, DomeResult::kBadValue);
        return;
    }
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n')) {
        line[--len] = '\0';
    }
    if (len == 0 || strpbrk(line, "\r\n") != nullptr) {
        refuse(req, port, DomeResult::kBadValue);
        return;
    }
    if (len > kDomeLinkLineMax) {
        refuse(req, port, DomeResult::kTooLong);
        return;
    }
    uint32_t senderIp = 0;
    if (!req.remoteIpV4(&senderIp)) {
        senderIp = 0;
    }
    const DomeLineAnswer answer = port.submit(line, senderIp);
    domeReply(req, answer.result, answer.why);
}
