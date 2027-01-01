// =============================================================================
// astropixels/src/dome_board.h
//
// The AstroPixels board's wiring that this firmware uses, set here and never
// from a board header (the env builds for wemos_d1_mini32, whose flash
// settings are the same as esp32dev's). Read from the AstroPixels pin
// assignments; the board and its module are identified on the droid by the
// test session.
//
// Nothing else is driven at start: the seven LED pins (front logic 15, rear
// logic 33, front PSI 32, rear PSI 23, holos 25, 26, 27) and the free AUX pins
// (2, 4, 5, 18, 19) stay as the reset left them, inputs, so a servo wired to
// one later sees no pulse at start. GPIO16/17 are the body link, GPIO0 the
// boot strap.
// =============================================================================
#pragma once

#include <stdint.h>

// The I2C bus the PCA9685 servo controllers sit on.
constexpr int DOME_I2C_SDA_PIN = 21;
constexpr int DOME_I2C_SCL_PIN = 22;

// The dome's I2C clock everywhere: the Arduino default of 100 kHz, which the
// previous dome firmware's Wire.begin() with no clock has run this wiring at.
// The body's own PCA9685_I2C_CLOCK_HZ (400 kHz, include/pca9685.h) stays the
// body's.
constexpr uint32_t DOME_I2C_CLOCK_HZ = 100000;

// protoR2link's slip ring to the body: Serial2, RX on GPIO16 and TX on GPIO17,
// at the lane's own baud, 8N1 (include/board_lane_wire.h
// kBoardLaneWire_protor2link).
constexpr int DOME_LINK_RX_PIN = 16;
constexpr int DOME_LINK_TX_PIN = 17;
