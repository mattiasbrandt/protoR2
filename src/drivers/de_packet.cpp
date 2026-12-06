// =============================================================================
// src/drivers/de_packet.cpp
//
// Dimension Engineering packet serial encoder. Contract, wire references and
// the commands this API refuses to express: include/de_packet.h.
//
// Pure logic: no Arduino, no heap, no file-scope mutable state.
// =============================================================================

#include "de_packet.h"

#include "config.h"  // SPEED_LIMIT_MAX - the Foot Mixer's output range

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

int16_t deFootSpeedToPower(int16_t footSpeed) {
    // int32 so -32768 has a magnitude and the multiply cannot overflow.
    int32_t mag = footSpeed < 0 ? -(int32_t)footSpeed : (int32_t)footSpeed;
    // Beyond the Foot Mixer's range: clamp to full scale. The DriveTask speed
    // cap and footMixBound() (include/foot_mixer.h) already hold every value
    // to +/-SPEED_LIMIT_MAX above the driver, so this is a second line only.
    if (mag > SPEED_LIMIT_MAX) mag = SPEED_LIMIT_MAX;
    // Round half away from zero: |SPEED_LIMIT_MAX| -> 127 exactly, 0 -> 0.
    const int32_t scaled = (mag * kDeFullScale + SPEED_LIMIT_MAX / 2) / SPEED_LIMIT_MAX;
    return (int16_t)(footSpeed < 0 ? -scaled : scaled);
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
                         DeMotor motor, int16_t footSpeed) {
    return deEncodeMotor(buf, bufSize, address, motor, deFootSpeedToPower(footSpeed));
}

size_t deEncodeSerialTimeout(uint8_t* buf, size_t bufSize, uint8_t address) {
    return writeFrame(buf, bufSize, address, kCmdSerialTimeout, kDeSerialTimeoutData);
}

size_t deEncodeWake(uint8_t* buf, size_t bufSize) {
    if (buf == nullptr || bufSize < kDeWakeLen) return 0;
    buf[0] = kDeWakeByte;
    return kDeWakeLen;
}
