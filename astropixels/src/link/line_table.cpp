// =============================================================================
// astropixels/src/link/line_table.cpp
//
// The line hand-off and the link's own rows (line_table.h).
// =============================================================================

#include "line_table.h"

#include <string.h>

namespace {

// The body's heartbeat. It makes a transport only where it came: the slip ring
// or UDP. USB and /api/cmd are no way back to the body, so a #PAHB there is
// taken and changes nothing.
DomeLineAnswer bodyHeartbeat(const DomeLineContext& ctx, const char*) {
    if (ctx.effects != nullptr) {
        if (ctx.source == DomeLineSource::kSerial) {
            ctx.effects->serialHb = true;
        } else if (ctx.source == DomeLineSource::kUdp) {
            ctx.effects->udpHb = true;
            ctx.effects->udpSenderIp = ctx.senderIp;
        }
    }
    return {DomeResult::kOk, DomeWhy::kNone};
}

// The body's address and name. Only from the slip ring, from the linked body:
// from anywhere else a network sender could make itself the linked body. The
// dome cannot tell a line the body wrote from one the body passed on to the
// slip ring for another host, so keeping others' link lines off the slip ring
// is the body's part.
DomeLineAnswer bodyAddress(const DomeLineContext& ctx, const char* line) {
    if (ctx.source != DomeLineSource::kSerial || !ctx.fromBody) {
        return {DomeResult::kBlocked, DomeWhy::kNotFromBody};
    }
    DomeLinkPaId id = {};
    if (!domeLinkReadPaId(line, &id)) {
        return {DomeResult::kBadValue, DomeWhy::kNone};
    }
    if (ctx.effects != nullptr) {
        ctx.effects->bodyAddress = true;
        ctx.effects->bodyIp = id.ip;
        memcpy(ctx.effects->bodyHost, id.host, sizeof(id.host));
    }
    return {DomeResult::kOk, DomeWhy::kNone};
}

// The body's WiFi settings, a line at a time (wifi_share.h). Only from the
// slip ring's linked body: the password never crosses the WiFi, and nobody
// else may set the network the dome joins. Taken before any generic log, so
// no copy of the line is logged, and every copy of it is to be wiped.
DomeLineAnswer wifiSharePart(const DomeLineContext& ctx, const char* line) {
    if (ctx.effects != nullptr) {
        ctx.effects->wipeLine = true;
    }
    if (ctx.source != DomeLineSource::kSerial || !ctx.fromBody || ctx.share == nullptr) {
        return {DomeResult::kBlocked, DomeWhy::kNeedsSlipRing};
    }
    switch (domeWifiShareTake(*ctx.share, line, ctx.nowMs)) {
        case DomeWifiShareStep::kPart:
            break;
        case DomeWifiShareStep::kComplete:
            if (ctx.effects != nullptr) {
                ctx.effects->shareComplete = true;
            }
            break;
        case DomeWifiShareStep::kDropped:
            if (ctx.effects != nullptr) {
                ctx.effects->shareDropped = true;
            }
            return {DomeResult::kBadValue, DomeWhy::kNone};
        case DomeWifiShareStep::kIgnored:
            return {DomeResult::kBadValue, DomeWhy::kNone};
    }
    return {DomeResult::kOk, DomeWhy::kNone};
}

}  // namespace

const DomeLineRow kDomeLineRows[] = {
    {kDomeLinkHeadPaHb, bodyHeartbeat},
    {kDomeLinkHeadPaId, bodyAddress},
    {kDomeLinkHeadPaWf, wifiSharePart},
};
const size_t kDomeLineRowCount = sizeof(kDomeLineRows) / sizeof(kDomeLineRows[0]);

DomeLineAnswer domeLineDispatch(const DomeLineRow* rows, size_t count, const DomeLineContext& ctx, const char* line) {
    for (size_t i = 0; i < count; i++) {
        if (domeLinkHeadIs(line, rows[i].head)) {
            return rows[i].handler(ctx, line);
        }
    }
    return {DomeResult::kUnknown, DomeWhy::kNone};
}
