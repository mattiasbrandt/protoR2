// =============================================================================
// src/drivers/vesc_uart_link.cpp
//
// The Flipsky Mini V6 MK5 VESC UART link: duty to two ESCs, ESC 2 behind ESC 1
// on CAN, and ESC 2's id found at start. Contract and rationale:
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
// above the seam), as COMM_SET_DUTY's duty: value / 1000 (#532). The codec
// clamps to -1..1 again, so a value outside the range cannot overdrive.
float footCommandToDuty(int16_t footCommand) {
    return (float)footCommand / 1000.0f;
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

// Starts a request whose reply is outstanding. The receiver is reset first,
// so a frame half-received before the request cannot be completed by the
// reply's bytes (include/vesc_packet.h, VescRxParser).
void sendPingCan(VescUartLink* link, const VescUartPort& port, uint32_t nowMs) {
    uint8_t payload[kVescPingCanPayloadLen];
    const size_t payloadLen = vescPayloadPingCan(payload, sizeof(payload));
    uint8_t frame[kVescShortFrameOverhead + kVescPingCanPayloadLen];
    const size_t len = vescFramePayload(frame, sizeof(frame), payload, payloadLen);
    vescRxReset(&link->rx);
    writeFrame(port, frame, len);
    link->requestInFlight = true;
    link->requestSentMs = nowMs;
}

// A complete frame arrived. Only a PING_CAN reply to a ping in flight means
// anything here: ESC 1 answers nothing else this link sends (COMM_SET_DUTY has
// no reply), so any other frame is line noise or a reply to a request from
// before begin, and is dropped.
void onFrame(VescUartLink* link, const uint8_t* payload, size_t len) {
    if (!link->requestInFlight || link->state != VescUartLinkState::Discovering) {
        return;
    }
    VescPingCanIds ids = {};
    if (!vescDecodePingCan(payload, len, &ids)) {
        return;
    }
    link->requestInFlight = false;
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
    } else if (ids.count == 0) {
        link->state = VescUartLinkState::RefusedNoId;
    } else {
        link->state = VescUartLinkState::RefusedManyIds;
    }
}

}  // namespace

size_t vescUartLinkEncodeDuty(uint8_t* out, size_t outSize, int16_t footCommand) {
    uint8_t payload[kVescSetDutyPayloadLen];
    const size_t payloadLen = vescPayloadSetDuty(payload, sizeof(payload), footCommandToDuty(footCommand));
    return vescFramePayload(out, outSize, payload, payloadLen);
}

size_t vescUartLinkEncodeForwardedDuty(uint8_t* out, size_t outSize, uint8_t canId,
                                       int16_t footCommand) {
    uint8_t payload[kVescSetDutyPayloadLen];
    const size_t payloadLen = vescPayloadSetDuty(payload, sizeof(payload), footCommandToDuty(footCommand));
    return vescFrameForwardCan(out, outSize, canId, payload, payloadLen);
}

void vescUartLinkBegin(VescUartLink* link, uint8_t esc2CanIdSetting) {
    memset(link, 0, sizeof(*link));
    vescRxReset(&link->rx);
    if (esc2CanIdSetting < kVescEsc2CanIdFind) {
        link->esc2CanId = esc2CanIdSetting;
        link->esc2CanIdFound = false;
        link->state = VescUartLinkState::Driving;
    } else {
        link->state = VescUartLinkState::Discovering;
    }
}

void vescUartLinkTick(VescUartLink* link, const VescUartPort& port, uint32_t nowMs,
                      int16_t leftFoot, int16_t rightFoot) {
    // 1. What ESC 1 sent. Bounded per tick; whatever is left waits in the
    // UART's own buffer for the next one.
    for (size_t n = 0; n < kVescUartLinkRxBytesPerTick; ++n) {
        const int b = port.read(port.ctx);
        if (b < 0) {
            break;
        }
        if (vescRxFeedByte(&link->rx, (uint8_t)b)) {
            onFrame(link, link->rx.payload, link->rx.len);
        }
    }

    // 2. A reply that did not come. Wrap-safe: the difference of two
    // millisecond counters is right across the 49-day rollover.
    if (link->requestInFlight && (uint32_t)(nowMs - link->requestSentMs) >= kVescPingReplyTimeoutMs) {
        vescRxReset(&link->rx);
        link->requestInFlight = false;
        if (link->pingTimeouts != UINT16_MAX) {
            ++link->pingTimeouts;
        }
    }

    // 3. Duty, every tick. Outside Driving the commanded duty is not the
    // link's to send: ESC 1 is held at zero and ESC 2, whose id is unknown or
    // in doubt, is not addressed at all.
    const bool driving = link->state == VescUartLinkState::Driving;
    uint8_t frame[kVescForwardedDutyFrameLen];
    writeFrame(port, frame, vescUartLinkEncodeDuty(frame, sizeof(frame), driving ? leftFoot : 0));
    if (driving) {
        writeFrame(port, frame,
                   vescUartLinkEncodeForwardedDuty(frame, sizeof(frame), link->esc2CanId, rightFoot));
    }

    // 4. Discovery's one request, once nothing else is in flight.
    if (link->state == VescUartLinkState::Discovering && !link->requestInFlight) {
        sendPingCan(link, port, nowMs);
    }
}
