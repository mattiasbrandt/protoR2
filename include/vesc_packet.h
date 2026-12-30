// =============================================================================
// include/vesc_packet.h
//
// VESC UART packet codec: framing, CRC-16, the request payloads the Flipsky
// VESC drive backend sends, the replies it reads, and a byte-at-a-time
// receiver.
//
// Wire truth is the VESC firmware, vedderb/bldc tag release_6_02 (#540):
//   comm/packet.c packet_send_packet() / try_decode_packet()  framing
//   util/crc.c crc16()                                         CRC-16
//   datatypes.h COMM_PACKET_ID                                 command ids
//   comm/commands.c commands_process_packet()                  payloads
//   confgenerator.c confgenerator_serialize_appconf()          appconf reply
//     (its first fields are the same at release_7_00, #632)
//   util/buffer.c                                              big-endian fields
// The firmware is GPL-3; this module is written independently from the wire
// format that source defines, and holds none of its code.
//
// Pure logic: no Arduino, no HardwareSerial, no FreeRTOS, no heap, no
// file-scope mutable state. Every function is reentrant; the receiver's state
// is a caller-owned struct. The UART backend (#544) owns the port and feeds
// this module one byte at a time.
// =============================================================================
#pragma once
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Limits
// -----------------------------------------------------------------------------

// Largest payload the firmware sends or accepts (comm/packet.h PACKET_MAX_PL_LEN).
// The GET_APPCONF reply is longer than 255 bytes, so the long (start byte 3)
// frame form is required on receive.
inline constexpr size_t kVescMaxPayloadLen = 512;

// Framing bytes around a payload: start byte, one or two length bytes,
// CRC (2), end byte.
inline constexpr size_t kVescShortFrameOverhead = 5;  // payload len 1..255
inline constexpr size_t kVescLongFrameOverhead  = 6;  // payload len 256..512

// Largest frame this codec writes or reads.
inline constexpr size_t kVescMaxFrameLen = kVescMaxPayloadLen + kVescLongFrameOverhead;

// -----------------------------------------------------------------------------
// Command ids: datatypes.h COMM_PACKET_ID, counted from COMM_FW_VERSION = 0.
// -----------------------------------------------------------------------------
inline constexpr uint8_t kVescCommSetDuty               = 5;
inline constexpr uint8_t kVescCommGetAppconf            = 17;
inline constexpr uint8_t kVescCommForwardCan            = 34;
inline constexpr uint8_t kVescCommGetValuesSelective    = 50;
inline constexpr uint8_t kVescCommPingCan               = 62;

// APPCONF_SIGNATURE (confgenerator.h) at the two releases whose app config is
// read. The layout changes with the firmware, so only a reply carrying one of
// these is parsed (#536); any other is reported as unreadable, never guessed.
// Both start the config with the same fields (#632), so one decoder reads
// either.
inline constexpr uint32_t kVescAppconfSignature602 = 486554156u;   // 0x1D003A2C, release_6_02
inline constexpr uint32_t kVescAppconfSignature700 = 2384027283u;  // 0x8E195E93, release_7_00

// -----------------------------------------------------------------------------
// CRC-16 (util/crc.c crc16()): CCITT polynomial 0x1021, initial value 0,
// no reflection, no final XOR. Computed over the payload only.
// -----------------------------------------------------------------------------
uint16_t vescCrc16(const uint8_t* data, size_t len);

// One-byte step of vescCrc16(), for a CRC built up as bytes arrive.
uint16_t vescCrc16Update(uint16_t crc, uint8_t b);

// -----------------------------------------------------------------------------
// Framing (comm/packet.c packet_send_packet())
//   len <= 255 : [2][len][payload][crc hi][crc lo][3]
//   len  > 255 : [3][len hi][len lo][payload][crc hi][crc lo][3]
// Both return the frame length, or 0 when len is 0 or over
// kVescMaxPayloadLen, or out cannot hold the whole frame. A partial frame is
// never written.
// -----------------------------------------------------------------------------
size_t vescFramePayload(uint8_t* out, size_t outSize,
                        const uint8_t* payload, size_t len);

// COMM_FORWARD_CAN (commands.c case COMM_FORWARD_CAN): frames
// [34][canId][payload...], where payload is an unframed request such as one
// vescPayloadSetDuty() wrote. The ESC re-sends payload on CAN to canId and the
// reply comes back untagged, so a caller keeps one forwarded request in flight.
size_t vescFrameForwardCan(uint8_t* out, size_t outSize, uint8_t canId,
                           const uint8_t* payload, size_t len);

// -----------------------------------------------------------------------------
// Request payloads (unframed). Each returns the payload length, or 0 when out
// is too small. Frame the result with vescFramePayload() or
// vescFrameForwardCan().
// -----------------------------------------------------------------------------

// COMM_SET_DUTY: [5][int32 BE duty x 100000]. The ESC divides by 100000
// (commands.c case COMM_SET_DUTY) and resets its command timeout. No reply.
// duty is clamped to -1..1 and rounded to the nearest step, so 0.6 is 60000;
// NaN is sent as 0 (stop).
inline constexpr size_t kVescSetDutyPayloadLen = 5;
size_t vescPayloadSetDuty(uint8_t* out, size_t outSize, float duty);

// COMM_PING_CAN: [62]. The ESC answers from its blocking command thread after
// scanning CAN ids 0..254 with a ~10 ms wait each (comm_can.c comm_can_ping()),
// so the reply takes seconds.
inline constexpr size_t kVescPingCanPayloadLen = 1;
size_t vescPayloadPingCan(uint8_t* out, size_t outSize);

// COMM_GET_VALUES_SELECTIVE: [50][uint32 BE mask].
inline constexpr size_t kVescGetValuesSelectivePayloadLen = 5;
size_t vescPayloadGetValuesSelective(uint8_t* out, size_t outSize, uint32_t mask);

// COMM_GET_APPCONF: [17].
inline constexpr size_t kVescGetAppconfPayloadLen = 1;
size_t vescPayloadGetAppconf(uint8_t* out, size_t outSize);

// -----------------------------------------------------------------------------
// GET_VALUES_SELECTIVE reply
//
// The reply is [50][uint32 mask echoed][fields in mask-bit order], each field
// only when its bit is set (commands.c case COMM_GET_VALUES_SELECTIVE). The
// drive backend asks for exactly kVescSelectiveDriveMask: the fields that feed
// DriveFeedback plus the status byte.
//   bit  0  temp_fet          int16  degC x 10
//   bit  2  avg motor current int32  A x 100
//   bit  7  rpm               int32  electrical RPM (mc_interface_get_rpm())
//   bit  8  input voltage     int16  V x 10
//   bit 21  status            uint8  bit 0 = timeout active,
//                                    bit 1 = kill switch active
// Values stay the wire's raw scaled integers; converting to DriveFeedback's
// units (V x 100, wheel RPM) is the backend's job.
// -----------------------------------------------------------------------------
inline constexpr uint32_t kVescSelectiveDriveMask =
    (1u << 0) | (1u << 2) | (1u << 7) | (1u << 8) | (1u << 21);

struct VescSelectiveValues {
    int16_t tempFetX10;          // bit 0
    int32_t motorCurrentX100;    // bit 2
    int32_t erpm;                // bit 7
    int16_t inputVoltageX10;     // bit 8
    bool    timeoutActive;       // bit 21, status bit 0
    bool    killSwitchActive;    // bit 21, status bit 1
};

// Decodes a reply to a kVescSelectiveDriveMask request. out must not be null.
// Returns false, leaving *out untouched, unless payload is a
// GET_VALUES_SELECTIVE reply whose echoed mask is exactly
// kVescSelectiveDriveMask and whose length is exactly that mask's field widths.
bool vescDecodeSelectiveDriveValues(const uint8_t* payload, size_t len,
                                    VescSelectiveValues* out);

// -----------------------------------------------------------------------------
// PING_CAN reply: [62][id][id]..., one byte per CAN id that answered, in
// ascending order (commands.c COMM_PING_CAN in the blocking thread, i = 0..254).
// An empty list is a valid reply.
// The asking ESC never lists its own id: a dual-motor ESC skips it
// (comm_can.c comm_can_ping()), and a single-motor ESC's ping frame goes onto
// the bus, which its CAN peripheral does not loop back (cancfg in comm_can.c
// sets no loopback mode). A dual-motor ESC does list its second motor's id,
// which it answers internally (comm_can_transmit_eid_replace()).
// -----------------------------------------------------------------------------
struct VescPingCanIds {
    const uint8_t* ids;  // points into the decoded payload: valid only as long
                         // as that payload is (see VescRxParser)
    size_t count;
};

// out must not be null. Returns false unless payload is a PING_CAN reply with
// ids strictly ascending and each at most 254.
bool vescDecodePingCan(const uint8_t* payload, size_t len, VescPingCanIds* out);

// -----------------------------------------------------------------------------
// GET_APPCONF reply: [17][uint32 signature][uint8 controller_id]
// [uint32 timeout_msec][float32_auto timeout_brake_current]...
// (confgenerator.c confgenerator_serialize_appconf()). Only those four fields
// are read; the rest of the config is never interpreted.
// -----------------------------------------------------------------------------
enum class VescAppconfResult : uint8_t {
    Readable,    // known signature, the timeout fields are in *out
    Unreadable,  // an appconf reply whose signature this codec does not know (#536)
    Malformed,   // not an appconf reply, or too short for its own signature
};

struct VescAppconfTimeout {
    uint8_t  controllerId;
    uint32_t timeoutMsec;
    float    timeoutBrakeCurrent;  // A
};

// out must not be null; it is written only for Readable.
VescAppconfResult vescDecodeAppconfTimeout(const uint8_t* payload, size_t len,
                                           VescAppconfTimeout* out);

// Decodes a value written by util/buffer.c buffer_append_float32_auto(). The
// encoder flushes subnormals to zero and otherwise lays the fields out as
// IEEE-754 binary32, so this reads the word as a float and maps an exponent
// field of 0 to a signed zero.
float vescDecodeFloat32Auto(const uint8_t* fourBytes);

// -----------------------------------------------------------------------------
// VescRxParser
//
// Byte-at-a-time receive state machine. Caller-owned; no heap, constant work
// per byte (the CRC is built up as the payload arrives), so it is safe to call
// from a real-time loop.
//
// Acceptance mirrors comm/packet.c try_decode_packet():
//   - start byte 2 (8-bit length, 1..255) or 3 (16-bit length, 255..512);
//     any other start byte, including the 24-bit form 4, is skipped
//   - a length outside those ranges, a bad end byte or a bad CRC rejects the
//     frame and the parser goes back to hunting for a start byte
// A rejected long-form length re-scans its two length bytes, so a stray 3 just
// ahead of a real frame costs nothing. A stray 2 does not: it reads the next
// byte as a short length and swallows the following frame, until a CRC
// failure or vescRxReset() puts the parser back to hunting. Unlike the firmware, a frame
// rejected at its CRC or end byte is not re-scanned for a start byte hidden in
// its payload: that would redo up to 512 CRC steps per rejection in the
// caller's loop. A reply lost that way is a reply that did not arrive, which
// the caller's reply timeout already handles.
//
// The parser has no clock. A stray start and length can leave it waiting for
// up to 512 payload bytes that never come. The caller therefore calls
// vescRxReset() before sending each request, as well as when its reply
// timeout expires. With one request in flight and untagged replies, that
// bounds joining a stream mid-frame to one lost reply.
//
// Call vescRxReset() before first use. The struct is about 522 bytes: keep it
// static or in the object that owns the port, not on a small task stack.
// -----------------------------------------------------------------------------
struct VescRxParser {
    uint8_t  payload[kVescMaxPayloadLen];
    uint16_t len;       // expected payload length of the frame in progress
    uint16_t idx;       // payload bytes received so far
    uint16_t crc;       // running CRC over payload[0..idx)
    uint16_t crcRx;     // CRC bytes as received
    uint8_t  state;     // private: VescRxState in vesc_packet.cpp
};

// Initialise, or drop any frame in progress.
void vescRxReset(VescRxParser* p);

// Feed one received byte. Returns true when it completed a valid frame; the
// payload is then p->payload[0..p->len) and stays valid until the next
// vescRxFeedByte() or vescRxReset() call on p.
// thread-safe: only from the task that owns p.
bool vescRxFeedByte(VescRxParser* p, uint8_t b);
