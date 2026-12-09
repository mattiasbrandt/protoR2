// =============================================================================
// include/de_packet.h
//
// Dimension Engineering packet serial encoder: the frames the droid sends a
// Sabertooth (feet) and a SyRen (dome) on one one-way 8N1 wire (#570).
//
// Wire truth is docs/spec-sheets/sabertooth-syren-packet-serial.md:
//   section 6.1 frame   [address 128..135][command 0..127][data 0..127][checksum]
//   section 6.2 checksum (address + command + data) & 0b01111111
//   section 6.3 commands 0/1 motor 1 forward/backward, 4/5 motor 2, 14 timeout
//   section 6.4 wake    0xAA alone, unframed (SyRen autobaud)
// The DE Arduino library is reference only; none of its code is here.
//
// What this API cannot say, on purpose. There is no public "send command N"
// function: a caller can produce only commands 0, 1, 4, 5 and 14 and the wake
// byte. Never expressible:
//   8-11  mixed mode. Switching between mixed and independent commands stops
//         the motors until both mixed values are re-sent (#564); the droid
//         drives the feet in independent mode only, mixed by the Foot Mixer.
//   15    baud. Written to EEPROM; the droid never changes the controller's
//         baud (#562).
//   16/17 ramping and deadband. Persist in EEPROM and apply in every mode,
//         R/C and analog included, after the droid is gone (#562, #564).
//   14 with data 0, or any timeout but 200 ms. Data 0 disables the timeout
//         rather than shortening it (spec sheet section 7.1), and #563 decided
//         200 ms, so the timeout frame takes no argument.
//
// Every encoder follows hoverboardDriveEncode()'s contract
// (include/drive_backend.h): the caller owns the buffer, the return value is
// the number of bytes written, 0 means bufSize cannot hold the whole frame
// (or an argument is out of range), and a partial frame is never written.
//
// Pure logic: no Arduino, no HardwareSerial, no FreeRTOS, no heap, no
// file-scope mutable state. Every function is reentrant and safe on a Core 1
// real-time path.
// =============================================================================
#pragma once
#include <stddef.h>
#include <stdint.h>

// -----------------------------------------------------------------------------
// Wire constants
// -----------------------------------------------------------------------------

// One command frame: address, command, data, checksum (spec sheet 6.1).
inline constexpr size_t kDeFrameLen = 4;

// The SyRen autobaud byte, sent alone and never framed (spec sheet 6.4).
// 0xAA is 170: not an address in 128..135, so a Sabertooth on the same wire
// is expected to ignore it (expected, unverified).
inline constexpr uint8_t kDeWakeByte = 0xAA;
inline constexpr size_t  kDeWakeLen  = 1;

// Valid address range (spec sheet 6.1: "at least 128"). Every byte after the
// address is 0..127, which is how devices sharing the wire find frame starts.
inline constexpr uint8_t kDeAddressMin = 128;
inline constexpr uint8_t kDeAddressMax = 135;

// The hobby's convention (spec sheet sections 5.2 and 8.1).
inline constexpr uint8_t kDeAddressFeet = 128;  // Sabertooth
inline constexpr uint8_t kDeAddressDome = 129;  // SyRen

// Full scale on the wire. The DE library clamps its throttle to +/-126
// (spec sheet section 9, divergence 1); this encoder reaches 127 (#564).
inline constexpr int16_t kDeFullScale = 127;

// The serial timeout the droid arms at begin() and re-arms once a second (#563, #577),
// and the command 14 data byte it becomes: 1 unit per 100 ms (spec sheet 7.1).
inline constexpr uint16_t kDeSerialTimeoutMs = 200;
inline constexpr uint8_t  kDeSerialTimeoutData = (uint8_t)(kDeSerialTimeoutMs / 100);
static_assert(kDeSerialTimeoutMs % 100 == 0,
              "command 14 counts whole 100 ms units; a timeout between units would be"
              " rounded on the wire, so state it as a multiple of 100 ms");
static_assert(kDeSerialTimeoutData >= 1 && kDeSerialTimeoutData <= 127,
              "command 14 data 0 DISABLES the timeout (spec sheet 7.1) and 127 is the"
              " largest data byte: the armed timeout must be 100..12700 ms");

// -----------------------------------------------------------------------------
// deChecksum()
// (address + command + data) & 0b01111111, summed as unsigned 8-bit values
// (spec sheet 6.2).
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
uint8_t deChecksum(uint8_t address, uint8_t command, uint8_t data);

// One foot's command on the drive seam's scale (include/foot_mixer.h: "The
// output keeps the seam's -1000..1000 scale"; 600 of 1000 is 60 % duty, #532).
inline constexpr int16_t kDeFootCommandFullScale = 1000;

// -----------------------------------------------------------------------------
// deFootCommandToPower()
// Scales one foot's command from the Foot Mixer (-1000..1000) to the wire's
// signed power, -127..127: +/-1000 is +/-127 and 0 is 0, so the default cap
// SPEED_LIMIT_MAX = 600 lands at 76, the same 60 % as the Flipsky Mini V6 MK5.
// A command outside -1000..1000 is held to it first, as footCommandToPulseUs()
// (include/foot_pulse.h) does. Truncates toward zero, so +n and -n land the
// same distance from stop.
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
int16_t deFootCommandToPower(int16_t footCommand);

// The two independent-mode channels (spec sheet 6.3). A SyRen has motor 1 only.
enum class DeMotor : uint8_t {
    One,  // commands 0 forward / 1 backward
    Two,  // commands 4 forward / 5 backward
};

// -----------------------------------------------------------------------------
// deEncodeMotor()
// One independent-mode drive frame: power >= 0 is forward (command 0 or 4)
// with data = power, power < 0 is backward (command 1 or 5) with data =
// -power. power is clamped to -127..127, so +/-127 is full scale and 0 is a
// stop. Returns kDeFrameLen, or 0 if bufSize < kDeFrameLen, buf is null or
// address is outside kDeAddressMin..kDeAddressMax.
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
size_t deEncodeMotor(uint8_t* buf, size_t bufSize, uint8_t address,
                     DeMotor motor, int16_t power);

// -----------------------------------------------------------------------------
// deEncodeFootMotor()
// deEncodeMotor() for one foot's Foot Mixer command:
// deFootCommandToPower(footCommand), then the frame. Same return contract.
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
size_t deEncodeFootMotor(uint8_t* buf, size_t bufSize, uint8_t address,
                         DeMotor motor, int16_t footCommand);

// -----------------------------------------------------------------------------
// deEncodeSerialTimeout()
// Command 14 arming kDeSerialTimeoutMs (data kDeSerialTimeoutData). Same
// return contract as deEncodeMotor(). Whether a SyRen or a Sabertooth 2x25 V1
// acts on it is undocumented (spec sheet 7.1): send it to the Sabertooth only.
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
size_t deEncodeSerialTimeout(uint8_t* buf, size_t bufSize, uint8_t address);

// -----------------------------------------------------------------------------
// deEncodeWake()
// The lone 0xAA autobaud byte. Returns kDeWakeLen, or 0 if buf is null or
// bufSize is 0. The caller owns the timing: at least 2 s after the SyRen powers
// up, and once (#562).
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
size_t deEncodeWake(uint8_t* buf, size_t bufSize);
