// =============================================================================
// src/drivers/vesc_packet.cpp
//
// VESC UART packet codec. Contract, wire references and the receiver's
// acceptance rules: include/vesc_packet.h.
//
// Pure logic: no Arduino, no heap, no file-scope mutable state.
// =============================================================================

#include "vesc_packet.h"

#include <cmath>     // std::isnan, std::lround
#include <string.h>  // memcpy

namespace {

// Start bytes (comm/packet.c packet_send_packet()). The end byte happens to be
// the same value as the long start byte.
constexpr uint8_t kStartShort = 2;
constexpr uint8_t kStartLong  = 3;
constexpr uint8_t kEndByte    = 3;

// A long frame never carries a length a short frame could have
// (try_decode_packet(): "A shorter packet should use less length bytes").
// Note the firmware's own boundary: it rejects a long length below 255 but
// accepts 255, although it only ever sends 255 in the short form.
constexpr uint16_t kLongMinLen = 255;

// Receiver states. Stored in VescRxParser::state as a uint8_t so the struct
// in the header does not need this enum.
enum VescRxState : uint8_t {
    kRxStart = 0,
    kRxLen8,
    kRxLenHi,
    kRxLenLo,
    kRxPayload,
    kRxCrcHi,
    kRxCrcLo,
    kRxEnd,
};

void putU32(uint8_t* out, uint32_t v) {
    out[0] = (uint8_t)(v >> 24);
    out[1] = (uint8_t)(v >> 16);
    out[2] = (uint8_t)(v >> 8);
    out[3] = (uint8_t)v;
}

uint32_t getU32(const uint8_t* in) {
    return ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) |
           ((uint32_t)in[2] << 8) | (uint32_t)in[3];
}

int16_t getI16(const uint8_t* in) {
    return (int16_t)(uint16_t)(((uint16_t)in[0] << 8) | (uint16_t)in[1]);
}

int32_t getI32(const uint8_t* in) {
    return (int32_t)getU32(in);
}

// Writes [header][prefix][payload][crc][end], with the CRC over prefix +
// payload. prefix carries FORWARD_CAN's two leading bytes so the forwarded
// payload is never copied into a scratch buffer first.
size_t writeFrame(uint8_t* out, size_t outSize,
                  const uint8_t* prefix, size_t prefixLen,
                  const uint8_t* payload, size_t len) {
    if (out == nullptr || (payload == nullptr && len > 0)) return 0;
    const size_t bodyLen = prefixLen + len;
    if (bodyLen == 0 || bodyLen > kVescMaxPayloadLen) return 0;

    const size_t overhead = bodyLen <= 255 ? kVescShortFrameOverhead
                                           : kVescLongFrameOverhead;
    const size_t frameLen = bodyLen + overhead;
    if (outSize < frameLen) return 0;

    size_t i = 0;
    if (bodyLen <= 255) {
        out[i++] = kStartShort;
        out[i++] = (uint8_t)bodyLen;
    } else {
        out[i++] = kStartLong;
        out[i++] = (uint8_t)(bodyLen >> 8);
        out[i++] = (uint8_t)(bodyLen & 0xFF);
    }
    if (prefixLen > 0) {
        memcpy(out + i, prefix, prefixLen);
        i += prefixLen;
    }
    if (len > 0) {
        memcpy(out + i, payload, len);
        i += len;
    }
    const uint16_t crc = vescCrc16(out + (i - bodyLen), bodyLen);
    out[i++] = (uint8_t)(crc >> 8);
    out[i++] = (uint8_t)(crc & 0xFF);
    out[i++] = kEndByte;
    return i;
}

// A start byte begins a frame; anything else is skipped while hunting.
void rxHunt(VescRxParser* p, uint8_t b) {
    if (b == kStartShort) {
        p->state = kRxLen8;
    } else if (b == kStartLong) {
        p->len = 0;
        p->state = kRxLenHi;
    } else {
        p->state = kRxStart;
    }
}

void rxBeginPayload(VescRxParser* p, uint16_t len) {
    p->len = len;
    p->idx = 0;
    p->crc = 0;
    p->state = kRxPayload;
}

}  // namespace

uint16_t vescCrc16Update(uint16_t crc, uint8_t b) {
    // Bitwise form of util/crc.c's table step
    // crc16_tab[((crc >> 8) ^ b) & 0xFF] ^ (crc << 8), polynomial 0x1021.
    crc ^= (uint16_t)((uint16_t)b << 8);
    for (int bit = 0; bit < 8; ++bit) {
        crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021)
                             : (uint16_t)(crc << 1);
    }
    return crc;
}

uint16_t vescCrc16(const uint8_t* data, size_t len) {
    uint16_t crc = 0;
    if (data == nullptr) return crc;
    for (size_t i = 0; i < len; ++i) crc = vescCrc16Update(crc, data[i]);
    return crc;
}

size_t vescFramePayload(uint8_t* out, size_t outSize,
                        const uint8_t* payload, size_t len) {
    return writeFrame(out, outSize, nullptr, 0, payload, len);
}

size_t vescFrameForwardCan(uint8_t* out, size_t outSize, uint8_t canId,
                           const uint8_t* payload, size_t len) {
    // An empty forwarded request would make the ESC send an empty CAN buffer;
    // there is nothing to forward.
    if (len == 0) return 0;
    const uint8_t prefix[2] = {kVescCommForwardCan, canId};
    return writeFrame(out, outSize, prefix, sizeof(prefix), payload, len);
}

size_t vescPayloadSetDuty(uint8_t* out, size_t outSize, float duty) {
    if (out == nullptr || outSize < kVescSetDutyPayloadLen) return 0;
    // NaN would make the int conversion undefined; a duty the codec cannot
    // read is sent as stop. |duty| > 1 is physically meaningless and would
    // overflow int32 for large values; the ESC clamps to its own max duty.
    if (std::isnan(duty)) duty = 0.0f;
    if (duty > 1.0f) duty = 1.0f;
    if (duty < -1.0f) duty = -1.0f;
    // Rounded, not truncated: 0.009f * 100000 is 899.99994 in float, which
    // truncation would send as 899.
    const int32_t scaled = (int32_t)std::lround(duty * 100000.0f);
    out[0] = kVescCommSetDuty;
    putU32(out + 1, (uint32_t)scaled);
    return kVescSetDutyPayloadLen;
}

size_t vescPayloadPingCan(uint8_t* out, size_t outSize) {
    if (out == nullptr || outSize < kVescPingCanPayloadLen) return 0;
    out[0] = kVescCommPingCan;
    return kVescPingCanPayloadLen;
}

size_t vescPayloadGetValuesSelective(uint8_t* out, size_t outSize, uint32_t mask) {
    if (out == nullptr || outSize < kVescGetValuesSelectivePayloadLen) return 0;
    out[0] = kVescCommGetValuesSelective;
    putU32(out + 1, mask);
    return kVescGetValuesSelectivePayloadLen;
}

size_t vescPayloadGetAppconf(uint8_t* out, size_t outSize) {
    if (out == nullptr || outSize < kVescGetAppconfPayloadLen) return 0;
    out[0] = kVescCommGetAppconf;
    return kVescGetAppconfPayloadLen;
}

bool vescDecodeSelectiveDriveValues(const uint8_t* payload, size_t len,
                                    VescSelectiveValues* out) {
    // [50][mask 4][temp_fet 2][motor current 4][rpm 4][vin 2][status 1]
    constexpr size_t kReplyLen = 1 + 4 + 2 + 4 + 4 + 2 + 1;
    if (payload == nullptr || out == nullptr || len != kReplyLen) return false;
    if (payload[0] != kVescCommGetValuesSelective) return false;
    if (getU32(payload + 1) != kVescSelectiveDriveMask) return false;

    size_t i = 5;
    VescSelectiveValues v;
    v.tempFetX10 = getI16(payload + i);       i += 2;
    v.motorCurrentX100 = getI32(payload + i); i += 4;
    v.erpm = getI32(payload + i);             i += 4;
    v.inputVoltageX10 = getI16(payload + i);  i += 2;
    const uint8_t status = payload[i];
    v.timeoutActive = (status & 0x01) != 0;
    v.killSwitchActive = (status & 0x02) != 0;
    *out = v;
    return true;
}

bool vescDecodePingCan(const uint8_t* payload, size_t len, VescPingCanIds* out) {
    if (payload == nullptr || out == nullptr || len < 1) return false;
    if (payload[0] != kVescCommPingCan) return false;
    // The firmware scans i = 0..254 once, in order, so a well-formed list is
    // strictly ascending and never holds 255.
    for (size_t i = 1; i < len; ++i) {
        if (payload[i] == 255) return false;
        if (i > 1 && payload[i] <= payload[i - 1]) return false;
    }
    out->ids = payload + 1;
    out->count = len - 1;
    return true;
}

float vescDecodeFloat32Auto(const uint8_t* fourBytes) {
    // For every value the encoder emits, its sign, exponent and mantissa
    // fields sit where IEEE-754 binary32 puts them, so the word is read as a
    // float directly. The one exception is the subnormal range, which the
    // encoder flushes to zero but which an all-zero exponent field would
    // otherwise decode as: an exponent field of 0 is therefore read as a
    // signed zero, whatever its mantissa bits.
    uint32_t bits = getU32(fourBytes);
    if ((bits & 0x7F800000u) == 0) bits &= 0x80000000u;
    float value;
    static_assert(sizeof(value) == sizeof(bits), "binary32 float required");
    memcpy(&value, &bits, sizeof(value));
    return value;
}

VescAppconfResult vescDecodeAppconfTimeout(const uint8_t* payload, size_t len,
                                           VescAppconfTimeout* out,
                                           uint32_t* signatureOut) {
    // [17][signature 4] is all an unknown configuration is read for.
    if (payload == nullptr || len < 5 || payload[0] != kVescCommGetAppconf) {
        return VescAppconfResult::Malformed;
    }
    const uint32_t signature = getU32(payload + 1);
    // The signature is checked before the length on purpose: another
    // firmware's config may be any length, and it is unreadable either way.
    if (signature != kVescAppconfSignature) {
        if (signatureOut != nullptr) *signatureOut = signature;
        return VescAppconfResult::Unreadable;
    }

    // [17][signature 4][controller_id 1][timeout_msec 4][brake current 4]
    constexpr size_t kTimeoutFieldsEnd = 1 + 4 + 1 + 4 + 4;
    if (len < kTimeoutFieldsEnd || out == nullptr) return VescAppconfResult::Malformed;
    if (signatureOut != nullptr) *signatureOut = signature;

    VescAppconfTimeout t;
    t.controllerId = payload[5];
    t.timeoutMsec = getU32(payload + 6);
    t.timeoutBrakeCurrent = vescDecodeFloat32Auto(payload + 10);
    *out = t;
    return VescAppconfResult::Readable;
}

void vescRxReset(VescRxParser* p) {
    if (p == nullptr) return;
    p->len = 0;
    p->idx = 0;
    p->crc = 0;
    p->crcRx = 0;
    p->state = kRxStart;
}

bool vescRxFeedByte(VescRxParser* p, uint8_t b) {
    if (p == nullptr) return false;

    switch (p->state) {
    case kRxLen8:
        // Zero-length packets are not supported by the firmware.
        if (b == 0) {
            rxHunt(p, b);
        } else {
            rxBeginPayload(p, b);
        }
        return false;

    case kRxLenHi:
        p->len = (uint16_t)((uint16_t)b << 8);
        p->state = kRxLenLo;
        return false;

    case kRxLenLo: {
        const uint16_t len = (uint16_t)(p->len | b);
        if (len < kLongMinLen || len > kVescMaxPayloadLen) {
            // Oversized or mis-formed, so the 3 was not a start byte: a stray
            // 3 just ahead of a real frame swallows its start and length.
            // Re-scan the two length bytes as fresh input. Bounded: neither
            // can complete a frame, and the second cannot reach this branch.
            const uint8_t hi = (uint8_t)(p->len >> 8);
            p->state = kRxStart;
            vescRxFeedByte(p, hi);
            vescRxFeedByte(p, b);
        } else {
            rxBeginPayload(p, len);
        }
        return false;
    }

    case kRxPayload:
        p->payload[p->idx++] = b;
        p->crc = vescCrc16Update(p->crc, b);
        if (p->idx >= p->len) p->state = kRxCrcHi;
        return false;

    case kRxCrcHi:
        p->crcRx = (uint16_t)((uint16_t)b << 8);
        p->state = kRxCrcLo;
        return false;

    case kRxCrcLo:
        p->crcRx = (uint16_t)(p->crcRx | b);
        p->state = kRxEnd;
        return false;

    case kRxEnd:
        if (b == kEndByte) {
            p->state = kRxStart;
            // A bad CRC drops the frame. The 3 was its end byte, not the
            // next frame's long start byte, so it is not hunted.
            return p->crcRx == p->crc;
        }
        // Bad end byte: the frame was misaligned. This byte may be the next
        // frame's start.
        rxHunt(p, b);
        return false;

    case kRxStart:
    default:
        rxHunt(p, b);
        return false;
    }
}
