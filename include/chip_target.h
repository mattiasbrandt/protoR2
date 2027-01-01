// =============================================================================
// include/chip_target.h
//
// Which chip this image is built for, as PA_CHIP_TARGET_ESP32 or
// PA_CHIP_TARGET_ESP32P4. Role-free: both firmwares read it (ADR 0072).
//
// - protoR2, the Body Controller, selects a Board Variant with PA_BOARD
//   (ADR 0028), and the chip follows from the board.
// - protoR2astropixels, the Dome Controller, has no Board Variant and no
//   PA_BOARD (ADR 0072 point 1). Its env names the chip directly with
//   -DPA_CHIP_TARGET_ESP32=1: the AstroPixels board is a classic ESP32
//   (ADR 0072 point 11).
//
// config.h includes this after its own "PA_BOARD must be defined" guard, so a
// body build without a PA_BOARD still fails there first.
//
// `#if defined` rather than `#if`: PA_CHIP_TARGET_* are presence macros defined
// only for the selected chip, not 0/1 Board Capability Gates.
// =============================================================================
#pragma once

// Board variant identifiers (compile-time):
#define PA_BOARD_ARTOO_ESP32   1  // artoo.uk Artoo Controller PCB on classic ESP32
#define PA_BOARD_FIREBEETLE2   2  // DFRobot FireBeetle 2 on ESP32-P4

// Chip target mapping (ADR 0028):
// - PA_BOARD_ARTOO_ESP32 targets ESP32 (classic)
// - PA_BOARD_FIREBEETLE2 targets ESP32-P4
#if defined(PA_BOARD)
  #if defined(PA_CHIP_TARGET_ESP32) || defined(PA_CHIP_TARGET_ESP32P4)
    #error "an env with a PA_BOARD takes its chip target from the board; do not also define PA_CHIP_TARGET_*"
  #endif
  #if PA_BOARD == PA_BOARD_ARTOO_ESP32
    #define PA_CHIP_TARGET_ESP32 1
  #elif PA_BOARD == PA_BOARD_FIREBEETLE2
    #define PA_CHIP_TARGET_ESP32P4 1
  #else
    #error "PA_BOARD value not recognized"
  #endif
#elif !defined(PA_CHIP_TARGET_ESP32) && !defined(PA_CHIP_TARGET_ESP32P4)
  #error "no chip target: a body env defines PA_BOARD, the dome env defines PA_CHIP_TARGET_ESP32"
#endif
