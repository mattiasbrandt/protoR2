// =============================================================================
// include/vesc_uart_link.h
//
// The Flipsky Mini V6 MK5 VESC UART link (#544): two ESCs, one per foot, on
// one drive lane. ESC 1 is on the UART; ESC 2 is behind it on a CAN cable and
// is reached by COMM_FORWARD_CAN (#535). Every tick sends COMM_SET_DUTY to
// both (#532), and ESC 2's CAN id is found with COMM_PING_CAN at start unless
// a builder setting names it.
//
// Pure logic, like the codec under it (include/vesc_packet.h): no Arduino, no
// HardwareSerial, no FreeRTOS, no heap, no clock of its own. The caller owns
// the state, hands in the time and a byte port, and calls one tick per drive
// frame. That is what lets the native build prove it with a fake serial; the
// drive backend (src/drivers/drive_backend_flipsky_vesc_uart.cpp) is the only
// production caller and adapts HardwareSerial to VescUartPort.
//
// The rules this module keeps, from the codec's facts (#540):
//   - ONE request in flight. Replies are untagged, so a second request sent
//     before the first is answered could have its reply read as the first's.
//     COMM_SET_DUTY has no reply and is not a request in this sense: duty goes
//     out every tick whatever is in flight.
//   - vescRxReset() before each request and when its reply times out.
//   - COMM_PING_CAN's reply takes seconds (ESC 1 scans ids 0..254), so
//     discovery is a state advanced by the tick, never a wait.
//   - The asking ESC never lists its own id; a dual-motor ESC does list its
//     second motor. So exactly one id in the reply is ESC 2. None, or more
//     than one, cannot be told apart from a miswired droid, and the link
//     refuses to drive rather than guess.
//
// What "refuses to drive" means on the wire: ESC 1 still gets a zero duty
// frame every tick, so it is held stopped rather than starved, and nothing is
// forwarded to an ESC 2 whose id is not known. The same holds while discovery
// is pending. The drive path's own zero frames (src/tasks/drive.cpp) are never
// suppressed here.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "vesc_packet.h"

// -----------------------------------------------------------------------------
// VescUartPort -- the byte port the link talks through.
// Production wraps HardwareSerial; a test wraps a buffer. Neither call may
// block: write() hands bytes to the driver, read() returns the next byte
// already received, or -1 when there is none.
// -----------------------------------------------------------------------------
struct VescUartPort {
    void* ctx;
    size_t (*write)(void* ctx, const uint8_t* data, size_t len);
    int (*read)(void* ctx);
};

// The ESC 2 id setting's value that means "find it": 255 is the CAN broadcast
// id, never one ESC's, so it cannot be an override (VESC ids are 0..254).
inline constexpr uint8_t kVescEsc2CanIdFind = 255;

// How long the link waits for the COMM_PING_CAN reply before resetting the
// receiver and asking again. ESC 1 scans ids 0..254 and waits about 10 ms on
// each that does not answer (include/vesc_packet.h, comm_can_ping()), so a
// full scan is about 2.6 s; this is twice that.
inline constexpr uint32_t kVescPingReplyTimeoutMs = 5000;

// The most received bytes one tick reads. At 115200 baud about 230 bytes
// arrive in a 20 ms tick, so a tick drains everything a full-rate stream can
// deliver; the bound keeps the tick's work constant if the line floods.
inline constexpr size_t kVescUartLinkRxBytesPerTick = 256;

// Longest frame one tick writes: a COMM_SET_DUTY forwarded to ESC 2,
// [2][len][34][id][5][duty x4][crc x2][3].
inline constexpr size_t kVescForwardedDutyFrameLen =
    kVescShortFrameOverhead + 2 + kVescSetDutyPayloadLen;

enum class VescUartLinkState : uint8_t {
    Discovering,    // looking for ESC 2's id; ESC 1 is held at zero duty
    Driving,        // ESC 2's id is known: both feet take the commanded duty
    RefusedNoId,    // the ping reply listed no id: ESC 2 is not on the CAN bus
    RefusedManyIds, // it listed more than one: which is ESC 2 cannot be told
};

struct VescUartLink {
    // About 540 B, the receiver (522 B) plus the link state: keep the whole link
    // static, never on a task's stack.
    VescRxParser rx;
    VescUartLinkState state;
    uint8_t esc2CanId;          // valid in Driving
    bool esc2CanIdFound;        // true when the ping found it, false when the setting named it
    bool requestInFlight;       // a request whose reply has not arrived or timed out
    uint32_t requestSentMs;
    uint16_t pingTimeouts;      // pings that went unanswered since begin
    // What the last ping reply listed, for the refusal's message: how many
    // ids, and the first two of them (copied out of the receiver's buffer,
    // which the next byte overwrites).
    uint8_t pingIdCount;
    uint8_t pingIds[2];
};

// Starts the link. esc2CanIdSetting is the builder's ESC 2 id: 0..254 names
// it and the link drives from the first tick; kVescEsc2CanIdFind (or any
// value above 254) makes the first tick send COMM_PING_CAN. Writes nothing.
void vescUartLinkBegin(VescUartLink* link, uint8_t esc2CanIdSetting);

// One drive tick. In this order:
//   1. reads what ESC 1 sent (at most kVescUartLinkRxBytesPerTick bytes) and
//      settles discovery if the ping reply is complete;
//   2. times the request in flight out after kVescPingReplyTimeoutMs, with a
//      receiver reset;
//   3. writes ESC 1's duty frame, and ESC 2's forwarded one when its id is
//      known -- every tick, whatever the state;
//   4. sends COMM_PING_CAN when discovering and nothing is in flight.
// leftFoot and rightFoot are the Foot Mixer's commands (include/foot_mixer.h),
// -1000..1000, sent as duty value / 1000 (#532). ESC 1 is the left foot and
// ESC 2 the right. Outside Driving both are ignored and ESC 1 gets zero.
// thread-safe: only from the task that owns the port and the link.
void vescUartLinkTick(VescUartLink* link, const VescUartPort& port, uint32_t nowMs,
                      int16_t leftFoot, int16_t rightFoot);

// Encodes one foot command as a COMM_SET_DUTY frame to ESC 1, or, with
// forwardToCanId, as the same request forwarded to that CAN id. Returns the
// frame length, or 0 when out is too small (nothing written). Pure.
size_t vescUartLinkEncodeDuty(uint8_t* out, size_t outSize, int16_t footCommand);
size_t vescUartLinkEncodeForwardedDuty(uint8_t* out, size_t outSize, uint8_t canId,
                                       int16_t footCommand);
