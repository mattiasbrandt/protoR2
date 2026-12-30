// =============================================================================
// include/vesc_uart_link.h
//
// The Flipsky Mini V6 MK5 VESC UART link (#544): two ESCs, one per foot, on
// one drive lane. ESC 1 is on the UART; ESC 2 is behind it on a CAN cable and
// is reached by COMM_FORWARD_CAN (#535). Every tick sends COMM_SET_DUTY to
// both (#532), and ESC 2's CAN id is found with COMM_PING_CAN at start unless
// a builder setting names it. Once both are driven, the link reads each ESC
// back (#547): its timeout settings once (COMM_GET_APPCONF, #536), then its
// telemetry over and over (COMM_GET_VALUES_SELECTIVE).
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
//     second motor. So exactly one id in the reply is ESC 2. More than one
//     cannot be told apart from a miswired droid, and the link refuses to
//     drive rather than guess. None is asked again for kVescEsc2SearchWindowMs
//     from the first ping, because ESC 2 may still be starting; a reply with
//     none after that refuses (operator, 2026-12-06 on #545).
//   - A reply is decoded only as the kind of request in flight (#547): its
//     command id must be that request's, so a reply to a request that already
//     timed out, arriving during the next one of another kind, is dropped.
//     Two requests of the same kind to the two ESCs are told apart where the
//     reply allows it (the app config names its CAN id) and by a quiet window
//     after a timeout where it does not (telemetry carries no id); see
//     kVescReadReplyTimeoutMs.
//   - The reads never write the ESC's configuration (#536) and never delay a
//     duty frame: duty is written before a request is started, every tick.
//
// What "refuses to drive" means on the wire: ESC 1 still gets a zero duty
// frame every tick, so it is held stopped rather than starved, and nothing is
// forwarded to an ESC 2 whose id is not known. The same holds while discovery
// is pending. The drive path's own zero frames (src/tasks/drive.cpp) are never
// suppressed here.
//
// Both feet or neither (operator, 2026-12-06 on #555): with ESC 2's id known,
// the commanded duty goes out only while both ESCs have answered a telemetry
// read within kVescBothAnsweredWindowMs. Otherwise both get a zero duty frame,
// every tick, ESC 2's forwarded to its id. An ESC 2 that never answers (a
// wrong id set) or stops answering (off the CAN bus) would leave ESC 1 driving
// one foot alone, and the droid pivots. This is a hold, not a latch: the feet
// take the commanded duty again once both answer.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "drive_backend.h"  // DriveFeedback - what the telemetry is mapped onto
#include "foot_mixer.h"     // FootMixSettings - which ESC is which foot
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

// The motor pole pairs Setting's range and default (components.footDrive.polePairs,
// src/config_settings.cpp). 15 is the usual count for a hoverboard hub motor
// (expected, unverified: no motor was counted for this). 64 pairs is a
// generous ceiling, not a VESC limit read from its source.
inline constexpr uint8_t kVescPolePairsMin = 1;
inline constexpr uint8_t kVescPolePairsMax = 64;
inline constexpr uint8_t kVescPolePairsDefault = 15;

// The Maximum duty Setting's range and default (components.footDrive.maxDutyPct,
// src/config_settings.cpp, #629), in percent. Over R/C PWM the ESC stretches
// full input to its own maximum duty, l_max_duty; over VESC UART the duty
// sent is absolute and l_max_duty only caps it (spec sheet 8.1, 8.2). The
// builder sets this to the ESC's value, and each foot's duty is scaled by it,
// so a preset gives close to the same speed on either connection. 100 is the
// duty as sent before the Setting existed; the range holds 95, the ESC's own
// default. The link holds it to 100, so it only ever lowers a duty.
inline constexpr uint8_t kVescMaxDutyPctMin = 5;
inline constexpr uint8_t kVescMaxDutyPctMax = 100;
inline constexpr uint8_t kVescMaxDutyPctDefault = 100;

// How long the link waits for the COMM_PING_CAN reply before resetting the
// receiver and asking again. ESC 1 scans ids 0..254 and waits about 10 ms on
// each that does not answer (include/vesc_packet.h, comm_can_ping()), so a
// full scan is about 2.6 s; this is twice that.
inline constexpr uint32_t kVescPingReplyTimeoutMs = 5000;

// How long an empty COMM_PING_CAN reply means "ask again" rather than "ESC 2
// is not there", counted from the first ping (operator, 2026-12-06 on #545).
// Two ESCs on one pack need not start together: ESC 1 can answer the first
// ping before ESC 2 is on the CAN bus. A reply with no id that arrives this
// long or longer after the first ping refuses (RefusedNoId). A reply with
// more than one id refuses at once, inside the window or not: waiting cannot
// make two ids one. About 10 s, so three or four full scans.
inline constexpr uint32_t kVescEsc2SearchWindowMs = 10000;

// The most received bytes one tick reads. At 115200 baud about 230 bytes
// arrive in a 20 ms tick, so a tick drains everything a full-rate stream can
// deliver; the bound keeps the tick's work constant if the line floods.
inline constexpr size_t kVescUartLinkRxBytesPerTick = 256;

// Longest frame one tick writes: a COMM_SET_DUTY forwarded to ESC 2,
// [2][len][34][id][5][duty x4][crc x2][3].
inline constexpr size_t kVescForwardedDutyFrameLen =
    kVescShortFrameOverhead + 2 + kVescSetDutyPayloadLen;

// How long a read (app config or telemetry) waits for its reply. ESC 1
// answers from its command thread at once; the longest reply, an app config,
// is a long (start byte 3) frame of a few hundred bytes, a few tens of ms at
// 115200 baud (an estimate, not measured on an ESC; ESC 2's comes back over
// CAN first). A read that times out is followed by a quiet window of the same length
// before the next request, in which anything that arrives is dropped: a
// telemetry reply carries no CAN id, and neither does an app config reply
// with an unknown signature (its layout is another firmware's), so this is
// what keeps a late reply from one ESC from being read as the other's. A
// reply later than twice this is
// the one case it does not cover, and its cost is one reading put on the
// wrong foot until the next one replaces it -- and, since #555, that reply
// counts as the other ESC answering for kVescBothAnsweredWindowMs, so it can
// keep both feet driving that long after the other ESC went quiet.
inline constexpr uint32_t kVescReadReplyTimeoutMs = 200;

// The least time between the starts of two reads. With one request in flight
// and reads taking turns between the ESCs, each ESC's telemetry is read about
// every 80 ms at the 50 Hz tick: a reply arrives inside one tick and the next
// read starts the tick after this interval.
inline constexpr uint32_t kVescReadIntervalMs = 25;

// How often each ESC is asked for its app config before the link gives up and
// says it could not be read. One answer is enough: the setting is the
// builder's, made in VESC Tool, and does not change while the droid runs.
inline constexpr uint8_t kVescAppconfAttempts = 3;

// How recent a telemetry reply from each ESC must be for the link to send the
// commanded duty rather than zero to both (both feet or neither, above).
// Healthy, each ESC answers about every 80 ms (kVescReadIntervalMs). One lost
// reply costs its kVescReadReplyTimeoutMs and the quiet window of the same
// length after it, 400 ms, before the reads go round again: the longest gap
// between one ESC's replies is then 500 ms at the 50 Hz tick (measured with
// test_native/test_vesc_uart_link's lost-reply case: a 500 ms window stops
// the feet there, 520 ms does not). Three reply timeouts,
// 600 ms, rides out one lost reply without stopping the droid mid-move; a
// second lost reply in a row from the same ESC takes it past the window, and
// both feet are held at zero. 600 ms is also under the 1000 ms an ESC times
// itself out after by default (#536).
inline constexpr uint32_t kVescBothAnsweredWindowMs = 3 * kVescReadReplyTimeoutMs;

// The two ESCs, as the link indexes them: ESC 1 on the UART, ESC 2 on CAN.
inline constexpr uint8_t kVescEsc1 = 0;
inline constexpr uint8_t kVescEsc2 = 1;
inline constexpr uint8_t kVescEscCount = 2;

// The request in the link's one slot.
enum class VescUartRequest : uint8_t {
    None,
    PingCan,    // discovery: which CAN ids answer ESC 1
    Appconf,    // COMM_GET_APPCONF to one ESC
    Values,     // COMM_GET_VALUES_SELECTIVE to one ESC
};

// What an ESC's app config says about a starved ESC (#536). The link reads
// it and reports it; it never writes it.
enum class VescAppconfVerdict : uint8_t {
    Pending,     // not answered yet
    Ok,          // a brake current is set and the timeout is on: a starved ESC brakes
    Coasts,      // timeout_brake_current is 0 A (the default), so a starved ESC
                 // releases the motor, or timeout_msec is 0, so it never times out
    Unreadable,  // the reply carries a signature of a firmware whose config is not read
    NoAnswer,    // kVescAppconfAttempts requests and no usable reply
};

// What the link has read back from one ESC.
struct VescUartEscReadback {
    VescAppconfVerdict appconf;
    uint8_t appconfAttempts;
    VescAppconfTimeout timeout;   // valid for Ok and Coasts
    VescSelectiveValues values;   // the last telemetry reply, raw wire units
    bool valuesSeen;              // a telemetry reply has arrived since begin
    bool valuesNew;               // one has arrived since the last feedback taken
    // One has arrived within kVescBothAnsweredWindowMs: set on the reply,
    // cleared by the tick once valuesAtMs is that old. A flag rather than the
    // time alone, so an ESC that never answered is never read as fresh.
    bool valuesFresh;
    uint32_t valuesAtMs;          // when the last telemetry reply arrived
};

enum class VescUartLinkState : uint8_t {
    Discovering,    // looking for ESC 2's id; ESC 1 is held at zero duty
    Driving,        // ESC 2's id is known: both feet take the commanded duty while
                    // both ESCs answer, and zero while either does not
                    // (waitingForBoth)
    RefusedNoId,    // ping replies listed no id for kVescEsc2SearchWindowMs:
                    // ESC 2 is not on the CAN bus
    RefusedManyIds, // it listed more than one: which is ESC 2 cannot be told
};

struct VescUartLink {
    // 644 B (sizeof in the native build, #555), the receiver (522 B) plus the
    // link state and what the ESCs read back: keep the whole link static,
    // never on a task's stack.
    VescRxParser rx;
    VescUartLinkState state;
    // In Driving: either ESC has not answered a telemetry read within
    // kVescBothAnsweredWindowMs, so both feet get zero duty this tick. True
    // from the first tick in Driving until both have answered. Written by the
    // tick only; one byte, so another task may read it without a lock.
    bool waitingForBoth;
    uint8_t esc2CanId;          // valid in Driving
    bool esc2CanIdFound;        // true when the ping found it, false when the setting named it
    VescUartRequest inFlight;   // the request whose reply has not arrived or timed out
    uint8_t inFlightEsc;        // kVescEsc1 or kVescEsc2, for a read
    uint32_t requestSentMs;
    uint32_t readGateFromMs;    // no read starts until readGateMs after this
    uint32_t readGateMs;        // 0 at begin: the first read waits for nothing
    uint8_t nextValuesEsc;      // whose telemetry is read next
    uint16_t pingTimeouts;      // pings that went unanswered since begin
    uint16_t pingEmptyReplies;  // ping replies with no id, asked again inside the window
    bool searchStarted;         // the first ping has been sent, at searchFromMs
    uint32_t searchFromMs;      // when the first ping was sent: the search window's start
    // What the last ping reply listed, for the refusal's message: how many
    // ids, and the first two of them (copied out of the receiver's buffer,
    // which the next byte overwrites).
    uint8_t pingIdCount;
    uint8_t pingIds[2];
    // What each ESC has told the link, indexed kVescEsc1 / kVescEsc2. Read
    // only while Driving.
    VescUartEscReadback esc[kVescEscCount];
};

// Starts the link. esc2CanIdSetting is the builder's ESC 2 id: 0..254 names
// it and the link is in Driving from the first tick, its feet held at zero
// until both ESCs answer; kVescEsc2CanIdFind (or any
// value above 254) makes the first tick send COMM_PING_CAN. Writes nothing.
void vescUartLinkBegin(VescUartLink* link, uint8_t esc2CanIdSetting);

// One drive tick. In this order:
//   1. reads what ESC 1 sent (at most kVescUartLinkRxBytesPerTick bytes),
//      settles discovery if the ping reply is complete -- or, for a reply
//      with no id inside kVescEsc2SearchWindowMs, clears the slot so the
//      ping is sent again -- and decodes a reply to the read in flight;
//   2. times the request in flight out (kVescPingReplyTimeoutMs for the ping,
//      kVescReadReplyTimeoutMs for a read), with a receiver reset;
//   3. writes ESC 1's duty frame, and ESC 2's forwarded one when its id is
//      known -- every tick, whatever the state and whatever is in flight.
//      The commanded duty only while both ESCs have answered within
//      kVescBothAnsweredWindowMs, zero to both otherwise (waitingForBoth);
//   4. when nothing is in flight, starts one request: COMM_PING_CAN while
//      discovering; while driving, each ESC's app config until it is answered
//      (ESC 1 first), then their telemetry in turn, no more often than
//      kVescReadIntervalMs.
// leftFoot and rightFoot are the Foot Mixer's commands (include/foot_mixer.h),
// -1000..1000, sent as duty value / 1000 (#532) scaled by maxDutyPct, the
// Maximum duty Setting in percent (#629): value / 1000 x maxDutyPct / 100.
// maxDutyPct is held to 100, so no caller can raise a duty; both ESCs take
// the same one. ESC 1 is the left foot and ESC 2 the right. Outside Driving
// both are ignored and ESC 1 gets zero; in Driving with waitingForBoth both
// are ignored and both ESCs get zero.
// thread-safe: only from the task that owns the port and the link.
void vescUartLinkTick(VescUartLink* link, const VescUartPort& port, uint32_t nowMs,
                      int16_t leftFoot, int16_t rightFoot, uint8_t maxDutyPct);

// The link's state as GET /api/status's footDrive.link word (#555):
// "finding" while discovering; "driving", or "waiting_both" while the feet
// are held for an ESC that has not answered (waitingForBoth); and
// "refused_no_id" / "refused_many_ids" for the two refusals. Reads state and
// waitingForBoth only, each one byte.
// thread-safe: yes, as the backend's linkWord() is (include/drive_backend.h).
const char* vescUartLinkWord(const VescUartLink& link);

// Whether the last tick held both feet at zero whatever it was given: outside
// Driving (ESC 1 at zero, ESC 2 not addressed), or in Driving while
// waitingForBoth. False only on a tick that sent the commanded duty. DriveTask
// resets the Drive Shaper on it (the backend's feetHeld(),
// include/drive_backend.h), so when the hold ends the feet ramp from zero
// rather than jump to the speed the shaper reached meanwhile. Reads state and
// waitingForBoth only. Pure.
bool vescUartLinkFeetHeld(const VescUartLink& link);

// Encodes one foot command, scaled by maxDutyPct as the tick scales it, as a
// COMM_SET_DUTY frame to ESC 1, or as the same request forwarded to canId.
// Returns the frame length, or 0 when out is too small (nothing written). Pure.
size_t vescUartLinkEncodeDuty(uint8_t* out, size_t outSize, int16_t footCommand, uint8_t maxDutyPct);
size_t vescUartLinkEncodeForwardedDuty(uint8_t* out, size_t outSize, uint8_t canId,
                                       int16_t footCommand, uint8_t maxDutyPct);

// -----------------------------------------------------------------------------
// Feedback: the two ESCs' telemetry as the drive seam's one DriveFeedback.
//
//   - wheel RPM: the VESC reports electrical RPM, which is the wheel's RPM
//     times the motor's pole pairs. The pole pairs are the builder's Setting
//     (components.footDrive.polePairs), the number VESC Tool's motor setup
//     already asks them for; the ESC's own copy is in its motor config, which
//     this link does not read. 0 is read as 1.
//   - which wheel: the Foot Mixer's settings (include/foot_mixer.h) put a foot
//     on an ESC, so they are undone here the same way. footSwap means ESC 1
//     carries the right foot; a reversed output means that ESC turns backwards
//     for a forward foot, so its RPM and current are negated. The RPM sign is
//     the motor's direction; that the current's sign follows it too
//     (torque in the motor's frame, not motoring versus braking) is expected,
//     unverified. Every reader today uses magnitudes only.
//   - battery: ESC 1's input voltage, V x 10 on the wire and V x 100 in
//     DriveFeedback. Both ESCs are on one pack, and ESC 1 is the one on the
//     wire.
//   - board temperature: the hotter of the two FETs, degC x 10 on both sides.
//   - kill switch: each ESC's status bit, on its foot by the same swap
//     (#545); killReported is always true here.
// Every value is held to int16 rather than wrapped.
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
DriveFeedback vescUartDriveFeedback(const VescSelectiveValues& esc1, const VescSelectiveValues& esc2,
                                    uint8_t polePairs, const FootMixSettings& mix);

// Takes one DriveFeedback when both ESCs have answered a telemetry read since
// the last one taken, and returns true; else returns false and leaves *out
// alone. A pair, not one ESC's reply: an ESC that goes quiet then stops the
// reports instead of leaving its foot's last reading standing under a fresh
// one, and the drive task's staleness rule (include/robot_state.h,
// driveFeedbackIsStale()) marks the feedback invalid.
// thread-safe: only from the task that owns the link.
bool vescUartLinkTakeFeedback(VescUartLink* link, uint8_t polePairs, const FootMixSettings& mix,
                              DriveFeedback* out);
