// =============================================================================
// include/pca9685_regs.h
//
// The PCA9685 itself: its registers, bits, timing and the addresses one board
// may be strapped to. Chip facts only, read from
// docs/spec-sheets/pca9685-servo-expander.md section 6, and role-free: the
// body's expander driver (include/pca9685.h) and the dome's servo controllers
// (ADR 0072) both read them. What either firmware does with the chip - its
// bus clock, its channels' names, when it writes - stays with that firmware.
// =============================================================================
#pragma once

#include <stdint.h>

// -----------------------------------------------------------------------------
// The chip
// -----------------------------------------------------------------------------
constexpr uint8_t PCA9685_CHANNEL_COUNT = 16;

// How long one bus transaction may take before it is a failure. A healthy
// channel write is ~140 us at 400 kHz and ~560 us at 100 kHz, so this is far
// past any answer the chip gives at either clock, and short enough that the
// worst case it adds to a release (one timeout, then the controller is not
// answering) stays a few milliseconds.
constexpr uint16_t PCA9685_BUS_TIMEOUT_MS = 5;

// The oscillator the prescale is computed against: 25 MHz is the datasheet's
// TYPICAL figure, and the chip may run anywhere from about 23 to 27 MHz (spec
// sheet 6.5). No trim (#306, decided 2026-09-30): a calibrated Output's ends
// were measured against the linkage through this same chip, so its error is in
// the numbers the builder recorded. An uncalibrated `safe range` width can be
// up to ~8 % off.
constexpr uint32_t PCA9685_OSC_HZ = 25000000;
constexpr uint32_t PCA9685_FRAME_HZ = 50;

// prescale = round(osc / (4096 * rate)) - 1 (spec sheet 6.4); 121 at 50 Hz.
constexpr uint8_t PCA9685_PRESCALE =
    (uint8_t)((PCA9685_OSC_HZ + (4096u * PCA9685_FRAME_HZ) / 2u) / (4096u * PCA9685_FRAME_HZ) - 1u);
static_assert(PCA9685_PRESCALE == 121, "spec sheet 6.4: the 50 Hz prescale is 121");

// One count of the 12-bit counter: (prescale + 1) oscillator cycles, 4.88 us.
// What the servo backend's catalogue reports as this member's resolution.
constexpr uint16_t PCA9685_TICK_NS =
    (uint16_t)(((uint32_t)PCA9685_PRESCALE + 1u) * 1000000u / (PCA9685_OSC_HZ / 1000u));

// The register map (spec sheet 6.1).
constexpr uint8_t PCA9685_REG_MODE1 = 0x00;
constexpr uint8_t PCA9685_REG_MODE2 = 0x01;
constexpr uint8_t PCA9685_REG_LED0_ON_L = 0x06;  // LEDn_ON_L = 06h + 4n
constexpr uint8_t PCA9685_REG_ALL_LED_OFF_H = 0xFD;
constexpr uint8_t PCA9685_REG_PRE_SCALE = 0xFE;

// MODE1 and MODE2 bits (spec sheet 6.2). ALLCALL is left clear in every MODE1
// this driver writes, so after bring-up the board no longer answers 0x70 at
// all; SUB1-3 stay clear for the same reason.
constexpr uint8_t PCA9685_MODE1_RESTART = 0x80;
constexpr uint8_t PCA9685_MODE1_AI = 0x20;
constexpr uint8_t PCA9685_MODE1_SLEEP = 0x10;
constexpr uint8_t PCA9685_MODE2_OUTDRV = 0x04;  // totem pole, the chip's default

// Bit 4 of LEDn_ON_H / LEDn_OFF_H: full-ON / full-OFF (spec sheet 6.3).
constexpr uint8_t PCA9685_LED_FULL = 0x10;

// The largest count a pulse may end on. 4096 sets the full-OFF bit - the
// channel switches off instead of driving a long pulse, Adafruit
// writeMicroseconds()'s unclamped trap (spec sheet 7.1) - so a count is never
// allowed to reach it.
constexpr uint16_t PCA9685_TICKS_MAX = 4095;

// "The SLEEP bit must be logic 0 for at least 500 us, before a logic 1 is
// written into the RESTART bit" (spec sheet 6.6). The wait is longer than the
// rule by a margin, because it is the oscillator settling and a wait that only
// just meets it is one a slow chip misses.
constexpr uint32_t PCA9685_RESTART_WAIT_US = 1000;
static_assert(PCA9685_RESTART_WAIT_US >= 500, "spec sheet 6.6: at least 500 us before RESTART");

// -----------------------------------------------------------------------------
// The address
// -----------------------------------------------------------------------------
// Slave address is `1 A5 A4 A3 A2 A1 A0` (spec sheet 6.8): base 0x40, plus the
// six jumpers.
constexpr uint8_t PCA9685_ADDRESS_DEFAULT = 0x40;
constexpr uint8_t PCA9685_ADDRESS_FIRST = 0x40;
constexpr uint8_t PCA9685_ADDRESS_LAST = 0x7F;

// The addresses one board may not be strapped to: 0x70 is LED All Call, which
// every PCA9685 on the bus acknowledges from power-up (spec sheet 6.2, 6.8),
// and 0x71-0x73 are the three sub-addresses - off by default, so no board
// answers them unless told to, and kept clear as a margin by the operator's
// decision (#306, 2026-09-30). The rule is the reference project's own
// (r2d2-astromech-simulator v1.79.0, arduino/MaestroPCA/src/MpcaScan.h:51),
// reimplemented here from the datasheet facts it encodes.
constexpr bool pca9685AddressReserved(uint8_t address) {
    return address == 0x70 || (address >= 0x71 && address <= 0x73);
}

// An address one board may be strapped to and this firmware will talk to.
constexpr bool pca9685AddressUsable(uint8_t address) {
    return address >= PCA9685_ADDRESS_FIRST && address <= PCA9685_ADDRESS_LAST &&
           !pca9685AddressReserved(address);
}
static_assert(pca9685AddressUsable(PCA9685_ADDRESS_DEFAULT), "the default address is a usable one");
