// =============================================================================
// src/drivers/de_packet.cpp
//
// Dimension Engineering packet serial encoder. Contract, wire references and
// the commands this API refuses to express: include/de_packet.h.
//
// Pure logic: no Arduino, no heap, no file-scope mutable state.
// =============================================================================

#include "de_packet.h"

namespace {

// Commands (spec sheet 6.3). Private on purpose: writeFrame() is the only
// path to the wire, and only these four names and the timeout reach it.
constexpr uint8_t kCmdMotor1Forward  = 0;
constexpr uint8_t kCmdMotor1Backward = 1;
constexpr uint8_t kCmdMotor2Forward  = 4;
constexpr uint8_t kCmdMotor2Backward = 5;
constexpr uint8_t kCmdSerialTimeout  = 14;

bool addressValid(uint8_t address) {
    return address >= kDeAddressMin && address <= kDeAddressMax;
}

// Writes one whole frame or nothing. command and data are 0..127 at every
// call site in this file.
size_t writeFrame(uint8_t* buf, size_t bufSize, uint8_t address,
                  uint8_t command, uint8_t data) {
    if (buf == nullptr || bufSize < kDeFrameLen || !addressValid(address)) return 0;
    buf[0] = address;
    buf[1] = command;
    buf[2] = data;
    buf[3] = deChecksum(address, command, data);
    return kDeFrameLen;
}

}  // namespace

uint8_t deChecksum(uint8_t address, uint8_t command, uint8_t data) {
    // The sum wraps as an unsigned 8-bit value before the mask, exactly as the
    // manual adds "unsigned 8 bit integers"; masking an int sum gives the same
    // low 7 bits either way.
    return (uint8_t)((address + command + data) & 0x7F);
}

int16_t deFootCommandToPower(int16_t footCommand) {
    // Hold to the seam's range first. DriveTask's speed cap and footMixBound()
    // (include/foot_mixer.h) already keep a foot inside +/-SPEED_LIMIT_MAX,
    // so this only guards a caller that skipped the mixer.
    int32_t held = footCommand;
    if (held > kDeFootCommandFullScale) {
        held = kDeFootCommandFullScale;
    } else if (held < -kDeFootCommandFullScale) {
        held = -kDeFootCommandFullScale;
    }
    // int32 product, truncated toward zero: +/-1000 -> +/-127, 600 -> 76.
    return (int16_t)(held * kDeFullScale / kDeFootCommandFullScale);
}

size_t deEncodeMotor(uint8_t* buf, size_t bufSize, uint8_t address,
                     DeMotor motor, int16_t power) {
    const bool backward = power < 0;
    int32_t mag = backward ? -(int32_t)power : (int32_t)power;
    if (mag > kDeFullScale) mag = kDeFullScale;  // full scale is 127, not the library's 126
    uint8_t command;
    if (motor == DeMotor::One) {
        command = backward ? kCmdMotor1Backward : kCmdMotor1Forward;
    } else {
        command = backward ? kCmdMotor2Backward : kCmdMotor2Forward;
    }
    return writeFrame(buf, bufSize, address, command, (uint8_t)mag);
}

size_t deEncodeFootMotor(uint8_t* buf, size_t bufSize, uint8_t address,
                         DeMotor motor, int16_t footCommand) {
    return deEncodeMotor(buf, bufSize, address, motor, deFootCommandToPower(footCommand));
}

size_t deEncodeSerialTimeout(uint8_t* buf, size_t bufSize, uint8_t address) {
    return writeFrame(buf, bufSize, address, kCmdSerialTimeout, kDeSerialTimeoutData);
}

size_t deEncodeWake(uint8_t* buf, size_t bufSize) {
    if (buf == nullptr || bufSize < kDeWakeLen) return 0;
    buf[0] = kDeWakeByte;
    return kDeWakeLen;
}
