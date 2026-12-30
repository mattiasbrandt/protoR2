// =============================================================================
// src/drivers/vesc_uart_link.cpp
//
// The Flipsky Mini V6 MK5 VESC UART link: duty to two ESCs, ESC 2 behind ESC 1
// on CAN, ESC 2's id found at start, and both read back. Contract and rationale:
// include/vesc_uart_link.h.
//
// Ungated on purpose, like the codec it calls (src/drivers/vesc_packet.cpp):
// the native build is an artoo-esp32 image, where the Flipsky Mini V6 MK5
// gate is 0, and this is the part a fake serial proves. Only the gated drive
// backend calls it, so an image without the gate links none of it: the
// firmware is built with -ffunction-sections and --gc-sections, which drop
// every function nothing reaches (checked with nm on artoo-esp32, #544).
// =============================================================================

#include "vesc_uart_link.h"

#include <string.h>

// The one frame buffer a tick writes from holds both duty frames: ESC 1's,
// [2][5][5][duty x4][crc x2][3], is two bytes shorter than the forwarded one.
static_assert(kVescShortFrameOverhead + kVescSetDutyPayloadLen <= kVescForwardedDutyFrameLen,
              "ESC 1's duty frame does not fit the tick's frame buffer");

namespace {

// One foot command, -1000..1000 (the Foot Mixer's range, already capped
// above the seam), as COMM_SET_DUTY's duty: value / 1000 (#532), scaled by the
// Maximum duty Setting (#629), held to 100 % so it only lowers. Scaled here,
// on the duty, not on the int16 foot command: the frame carries the duty in
// 1/100000, and a foot command scaled at a low percentage would lose whole
// steps. One division of exact integers: at 100 % it rounds to the same float
// as value / 1000, so the frame is byte for byte the one sent before. The
// codec clamps to -1..1 again, so a value outside the range cannot overdrive.
float footCommandToDuty(int16_t footCommand, uint8_t maxDutyPct) {
    const int32_t pct = maxDutyPct > kVescMaxDutyPctMax ? kVescMaxDutyPctMax : maxDutyPct;
    return (float)((int32_t)footCommand * pct) / (1000.0f * (float)kVescMaxDutyPctMax);
}

void writeFrame(const VescUartPort& port, const uint8_t* frame, size_t len) {
    // len is 0 only when a frame buffer is too small for its frame, which the
    // buffers' sizes rule out (each is sized from the frame it holds, and the
    // static_assert above covers the shared one). A partial or empty frame is
    // never written.
    if (len != 0) {
        port.write(port.ctx, frame, len);
    }
}

// Starts a request whose reply is outstanding: the frame is written and the
// slot is taken. The receiver is reset first, so a frame half-received before
// the request cannot be completed by the reply's bytes (include/vesc_packet.h,
// VescRxParser).
void startRequest(VescUartLink* link, const VescUartPort& port, uint32_t nowMs,
                  VescUartRequest kind, uint8_t esc, const uint8_t* frame, size_t len) {
    vescRxReset(&link->rx);
    writeFrame(port, frame, len);
    link->inFlight = kind;
    link->inFlightEsc = esc;
    link->requestSentMs = nowMs;
}

void sendPingCan(VescUartLink* link, const VescUartPort& port, uint32_t nowMs) {
    uint8_t payload[kVescPingCanPayloadLen];
    const size_t payloadLen = vescPayloadPingCan(payload, sizeof(payload));
    uint8_t frame[kVescShortFrameOverhead + kVescPingCanPayloadLen];
    const size_t len = vescFramePayload(frame, sizeof(frame), payload, payloadLen);
    startRequest(link, port, nowMs, VescUartRequest::PingCan, kVescEsc1, frame, len);
    if (!link->searchStarted) {
        link->searchStarted = true;
        link->searchFromMs = nowMs;
    }
}

// A read to one ESC: framed for ESC 1, forwarded over CAN for ESC 2.
void sendRead(VescUartLink* link, const VescUartPort& port, uint32_t nowMs,
              VescUartRequest kind, uint8_t esc) {
    uint8_t payload[kVescGetValuesSelectivePayloadLen];
    static_assert(kVescGetAppconfPayloadLen <= sizeof(payload),
                  "the read payload buffer does not hold COMM_GET_APPCONF");
    const size_t payloadLen =
        kind == VescUartRequest::Appconf
            ? vescPayloadGetAppconf(payload, sizeof(payload))
            : vescPayloadGetValuesSelective(payload, sizeof(payload), kVescSelectiveDriveMask);
    // The longest read frame: COMM_GET_VALUES_SELECTIVE forwarded to ESC 2,
    // [2][len][34][id][50][mask x4][crc x2][3].
    uint8_t frame[kVescShortFrameOverhead + 2 + kVescGetValuesSelectivePayloadLen];
    const size_t len = esc == kVescEsc2
                           ? vescFrameForwardCan(frame, sizeof(frame), link->esc2CanId, payload, payloadLen)
                           : vescFramePayload(frame, sizeof(frame), payload, payloadLen);
    startRequest(link, port, nowMs, kind, esc, frame, len);
    link->readGateFromMs = nowMs;
    link->readGateMs = kVescReadIntervalMs;
}

// The ping reply. Only while discovering: the ping is never sent otherwise.
// nowMs is when the reply arrived, which is what the search window is held
// against: a reply with no id inside it frees the slot, so the next tick
// pings again (kVescEsc2SearchWindowMs). searchStarted is always true here,
// since a reply is decoded only while a ping is in flight.
void onPingCanReply(VescUartLink* link, const uint8_t* payload, size_t len, uint32_t nowMs) {
    VescPingCanIds ids = {};
    if (link->state != VescUartLinkState::Discovering || !vescDecodePingCan(payload, len, &ids)) {
        return;
    }
    link->inFlight = VescUartRequest::None;
    // ids.ids points into the receiver's buffer, which the next byte fed
    // overwrites: what the refusal message needs is copied out now.
    link->pingIdCount = (uint8_t)(ids.count > 255 ? 255 : ids.count);
    memset(link->pingIds, 0, sizeof(link->pingIds));
    for (size_t i = 0; i < ids.count && i < sizeof(link->pingIds); ++i) {
        link->pingIds[i] = ids.ids[i];
    }
    if (ids.count == 1) {
        link->esc2CanId = ids.ids[0];
        link->esc2CanIdFound = true;
        link->state = VescUartLinkState::Driving;
        link->waitingForBoth = true;  // set now, not at this tick's duty: a status read between says so
    } else if (ids.count == 0) {
        // Wrap-safe, as every interval in this file is.
        if ((uint32_t)(nowMs - link->searchFromMs) < kVescEsc2SearchWindowMs) {
            if (link->pingEmptyReplies != UINT16_MAX) {
                ++link->pingEmptyReplies;
            }
        } else {
            link->state = VescUartLinkState::RefusedNoId;
        }
    } else {
        link->state = VescUartLinkState::RefusedManyIds;
    }
}

// The app config reply (#536). Read, never written back. A reply the codec
// calls Malformed -- too short for its own signature -- is not an answer: the
// read stays in flight and times out into another attempt.
void onAppconfReply(VescUartLink* link, const uint8_t* payload, size_t len) {
    VescUartEscReadback& esc = link->esc[link->inFlightEsc];
    VescAppconfTimeout timeout = {};
    const VescAppconfResult result = vescDecodeAppconfTimeout(payload, len, &timeout);
    if (result == VescAppconfResult::Malformed) {
        return;
    }
    if (result == VescAppconfResult::Readable) {
        // The config names the ESC's own CAN id, so a reply is checked
        // against the ESC it was asked of: ESC 2's must carry ESC 2's id and
        // ESC 1's must not. One that fails is the other ESC's, late, and is
        // dropped like any reply that is not this request's.
        const bool fromEsc2 = timeout.controllerId == link->esc2CanId;
        if (fromEsc2 != (link->inFlightEsc == kVescEsc2)) {
            return;
        }
        esc.timeout = timeout;
        // Of the 1000 ms / 0 A defaults (#536) it is the 0 A that coasts: a
        // brake current of 0 A releases the motor whatever the timeout
        // (docs/spec-sheets/flipsky-vesc-foot-drive.md, "The motor timeout
        // stops nothing"), so it warns with any timeout; and a timeout of 0
        // never fires at all, which is worse again.
        esc.appconf = (timeout.timeoutBrakeCurrent > 0.0f && timeout.timeoutMsec != 0)
                          ? VescAppconfVerdict::Ok
                          : VescAppconfVerdict::Coasts;
    } else {
        // An Unreadable reply carries no controller id this codec can read
        // (the layout after the signature is another firmware's), so it
        // cannot be checked against the ESC asked: it is taken as that
        // ESC's. Only a reply later than the quiet window could be the other
        // ESC's (kVescReadReplyTimeoutMs).
        esc.appconf = VescAppconfVerdict::Unreadable;
    }
    link->inFlight = VescUartRequest::None;
}

// nowMs is when the reply arrived: what kVescBothAnsweredWindowMs is held
// against.
void onValuesReply(VescUartLink* link, const uint8_t* payload, size_t len, uint32_t nowMs) {
    VescSelectiveValues values = {};
    if (!vescDecodeSelectiveDriveValues(payload, len, &values)) {
        return;
    }
    VescUartEscReadback& esc = link->esc[link->inFlightEsc];
    esc.values = values;
    esc.valuesSeen = true;
    esc.valuesNew = true;
    esc.valuesFresh = true;
    esc.valuesAtMs = nowMs;
    link->inFlight = VescUartRequest::None;
}

// A complete frame arrived. It is decoded only as the request in flight, and
// only if its command id is that request's: replies are untagged, so a frame
// of any other kind is line noise or a reply to a request that already timed
// out, and is dropped. With nothing in flight every frame is dropped.
void onFrame(VescUartLink* link, const uint8_t* payload, size_t len, uint32_t nowMs) {
    if (len == 0) {
        return;
    }
    switch (link->inFlight) {
        case VescUartRequest::PingCan:
            if (payload[0] == kVescCommPingCan) {
                onPingCanReply(link, payload, len, nowMs);
            }
            break;
        case VescUartRequest::Appconf:
            if (payload[0] == kVescCommGetAppconf) {
                onAppconfReply(link, payload, len);
            }
            break;
        case VescUartRequest::Values:
            if (payload[0] == kVescCommGetValuesSelective) {
                onValuesReply(link, payload, len, nowMs);
            }
            break;
        case VescUartRequest::None:
            break;
    }
}

// The request that timed out. Only an unanswered ping counts as a ping
// timeout (the backend logs those); an app config read counts an attempt,
// and the last attempt gives up on it. After a read, nothing new is asked
// for a reply timeout's length, so a reply that is merely late lands in an
// empty slot and is dropped (kVescReadReplyTimeoutMs).
void onRequestTimeout(VescUartLink* link, uint32_t nowMs) {
    vescRxReset(&link->rx);
    const VescUartRequest kind = link->inFlight;
    link->inFlight = VescUartRequest::None;
    if (kind == VescUartRequest::PingCan) {
        if (link->pingTimeouts != UINT16_MAX) {
            ++link->pingTimeouts;
        }
        return;
    }
    link->readGateFromMs = nowMs;
    link->readGateMs = kVescReadReplyTimeoutMs;
    if (kind == VescUartRequest::Appconf) {
        VescUartEscReadback& esc = link->esc[link->inFlightEsc];
        if (esc.appconfAttempts >= kVescAppconfAttempts) {
            esc.appconf = VescAppconfVerdict::NoAnswer;
        }
    }
}

// The next read while driving: an app config still to be answered, ESC 1's
// first, else the telemetry of the ESC whose turn it is.
void startNextRead(VescUartLink* link, const VescUartPort& port, uint32_t nowMs) {
    for (uint8_t i = 0; i < kVescEscCount; ++i) {
        VescUartEscReadback& esc = link->esc[i];
        if (esc.appconf == VescAppconfVerdict::Pending) {
            ++esc.appconfAttempts;
            sendRead(link, port, nowMs, VescUartRequest::Appconf, i);
            return;
        }
    }
    const uint8_t esc = link->nextValuesEsc;
    link->nextValuesEsc = (uint8_t)((esc + 1) % kVescEscCount);
    sendRead(link, port, nowMs, VescUartRequest::Values, esc);
}

// One wire value as a DriveFeedback field: held to int16 rather than wrapped.
int16_t clampToInt16(int32_t v) {
    if (v > INT16_MAX) {
        return INT16_MAX;
    }
    if (v < INT16_MIN) {
        return INT16_MIN;
    }
    return (int16_t)v;
}

// The same, for a direction-signed value from an ESC that turns backwards for
// a forward foot. Clamped before it is negated, so INT32_MIN cannot overflow.
int16_t footSigned(int32_t v, bool reversed) {
    const int32_t clamped = clampToInt16(v);
    return clampToInt16(reversed ? -clamped : clamped);
}

}  // namespace

size_t vescUartLinkEncodeDuty(uint8_t* out, size_t outSize, int16_t footCommand, uint8_t maxDutyPct) {
    uint8_t payload[kVescSetDutyPayloadLen];
    const size_t payloadLen =
        vescPayloadSetDuty(payload, sizeof(payload), footCommandToDuty(footCommand, maxDutyPct));
    return vescFramePayload(out, outSize, payload, payloadLen);
}

size_t vescUartLinkEncodeForwardedDuty(uint8_t* out, size_t outSize, uint8_t canId,
                                       int16_t footCommand, uint8_t maxDutyPct) {
    uint8_t payload[kVescSetDutyPayloadLen];
    const size_t payloadLen =
        vescPayloadSetDuty(payload, sizeof(payload), footCommandToDuty(footCommand, maxDutyPct));
    return vescFrameForwardCan(out, outSize, canId, payload, payloadLen);
}

void vescUartLinkBegin(VescUartLink* link, uint8_t esc2CanIdSetting) {
    memset(link, 0, sizeof(*link));
    vescRxReset(&link->rx);
    if (esc2CanIdSetting < kVescEsc2CanIdFind) {
        link->esc2CanId = esc2CanIdSetting;
        link->esc2CanIdFound = false;
        link->state = VescUartLinkState::Driving;
        link->waitingForBoth = true;  // neither ESC has answered yet
    } else {
        link->state = VescUartLinkState::Discovering;
    }
}

void vescUartLinkTick(VescUartLink* link, const VescUartPort& port, uint32_t nowMs,
                      int16_t leftFoot, int16_t rightFoot, uint8_t maxDutyPct) {
    // 1. What ESC 1 sent. Bounded per tick; whatever is left waits in the
    // UART's own buffer for the next one.
    for (size_t n = 0; n < kVescUartLinkRxBytesPerTick; ++n) {
        const int b = port.read(port.ctx);
        if (b < 0) {
            break;
        }
        if (vescRxFeedByte(&link->rx, (uint8_t)b)) {
            onFrame(link, link->rx.payload, link->rx.len, nowMs);
        }
    }

    // 2. A reply that did not come. Wrap-safe: the difference of two
    // millisecond counters is right across the 49-day rollover.
    if (link->inFlight != VescUartRequest::None) {
        const uint32_t timeoutMs = link->inFlight == VescUartRequest::PingCan ? kVescPingReplyTimeoutMs
                                                                              : kVescReadReplyTimeoutMs;
        if ((uint32_t)(nowMs - link->requestSentMs) >= timeoutMs) {
            onRequestTimeout(link, nowMs);
        }
    }

    // 3. Duty, every tick. Outside Driving the commanded duty is not the
    // link's to send: ESC 1 is held at zero and ESC 2, whose id is unknown or
    // in doubt, is not addressed at all. In Driving it is sent only while both
    // ESCs have answered within kVescBothAnsweredWindowMs: both feet or
    // neither, so one ESC that has gone quiet holds both at zero. A reply that
    // has aged out is cleared here, every tick, so the check is wrap-safe.
    bool bothAnswering = true;
    for (uint8_t i = 0; i < kVescEscCount; ++i) {
        VescUartEscReadback& esc = link->esc[i];
        if (esc.valuesFresh && (uint32_t)(nowMs - esc.valuesAtMs) >= kVescBothAnsweredWindowMs) {
            esc.valuesFresh = false;
        }
        bothAnswering = bothAnswering && esc.valuesFresh;
    }
    const bool driving = link->state == VescUartLinkState::Driving;
    link->waitingForBoth = driving && !bothAnswering;
    const bool commanded = driving && bothAnswering;
    uint8_t frame[kVescForwardedDutyFrameLen];
    writeFrame(port, frame,
               vescUartLinkEncodeDuty(frame, sizeof(frame), commanded ? leftFoot : 0, maxDutyPct));
    if (driving) {
        writeFrame(port, frame,
                   vescUartLinkEncodeForwardedDuty(frame, sizeof(frame), link->esc2CanId,
                                                   commanded ? rightFoot : 0, maxDutyPct));
    }

    // 4. The one request, once nothing is in flight and after this tick's
    // duty: discovery's ping, or once both ESCs are driven a read. No read
    // before Driving: ESC 2's id is not known until then. The read gate is
    // timed wrap-safe, as the timeout above is.
    if (link->inFlight != VescUartRequest::None) {
        return;
    }
    if (link->state == VescUartLinkState::Discovering) {
        sendPingCan(link, port, nowMs);
    } else if (link->state == VescUartLinkState::Driving &&
               (uint32_t)(nowMs - link->readGateFromMs) >= link->readGateMs) {
        startNextRead(link, port, nowMs);
    }
}

const char* vescUartLinkWord(const VescUartLink& link) {
    switch (link.state) {
        case VescUartLinkState::Discovering:
            return "finding";
        case VescUartLinkState::Driving:
            return link.waitingForBoth ? "waiting_both" : "driving";
        case VescUartLinkState::RefusedNoId:
            return "refused_no_id";
        case VescUartLinkState::RefusedManyIds:
            return "refused_many_ids";
    }
    return "finding";  // unreachable: every state is named above
}

bool vescUartLinkFeetHeld(const VescUartLink& link) {
    return link.state != VescUartLinkState::Driving || link.waitingForBoth;
}

DriveFeedback vescUartDriveFeedback(const VescSelectiveValues& esc1, const VescSelectiveValues& esc2,
                                    uint8_t polePairs, const FootMixSettings& mix) {
    const int32_t pairs = polePairs == 0 ? 1 : polePairs;
    // Each ESC's own sense of forward, undone: a reversed output turns its
    // motor backwards for a forward foot (include/foot_mixer.h). ESC 1 is
    // the mixer's left output and ESC 2 its right, before any swap is undone.
    const int16_t rpm1 = footSigned(esc1.erpm / pairs, mix.reverseLeft);
    const int16_t rpm2 = footSigned(esc2.erpm / pairs, mix.reverseRight);
    const int16_t current1 = footSigned(esc1.motorCurrentX100, mix.reverseLeft);
    const int16_t current2 = footSigned(esc2.motorCurrentX100, mix.reverseRight);

    DriveFeedback fb = {};
    fb.batteryRaw = clampToInt16((int32_t)esc1.inputVoltageX10 * 10);
    fb.boardTempRaw = esc1.tempFetX10 > esc2.tempFetX10 ? esc1.tempFetX10 : esc2.tempFetX10;
    // footSwap puts the right foot on ESC 1.
    fb.speedL = mix.swap ? rpm2 : rpm1;
    fb.speedR = mix.swap ? rpm1 : rpm2;
    fb.currentL = mix.swap ? current2 : current1;
    fb.currentR = mix.swap ? current1 : current2;
    // Each ESC's kill switch (status bit 21, bit 1), on its foot the same way.
    fb.killReported = true;
    fb.killL = mix.swap ? esc2.killSwitchActive : esc1.killSwitchActive;
    fb.killR = mix.swap ? esc1.killSwitchActive : esc2.killSwitchActive;
    return fb;
}

bool vescUartLinkTakeFeedback(VescUartLink* link, uint8_t polePairs, const FootMixSettings& mix,
                              DriveFeedback* out) {
    VescUartEscReadback& esc1 = link->esc[kVescEsc1];
    VescUartEscReadback& esc2 = link->esc[kVescEsc2];
    if (!esc1.valuesNew || !esc2.valuesNew) {
        return false;
    }
    *out = vescUartDriveFeedback(esc1.values, esc2.values, polePairs, mix);
    esc1.valuesNew = false;
    esc2.valuesNew = false;
    return true;
}
