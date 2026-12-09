// =============================================================================
// include/sabertooth_baud.h
//
// The Sabertooth's baud as a droid Setting (#578): the rates a builder may
// pick to match a Sabertooth set to another one, and the rate a stored value
// names.
//
// The Setting only matches the droid to the controller. The droid never sends
// command 15 and never writes the controller's own baud (#562): a builder who
// changed it did so in DEScribe, or with the controller's DIP switches or tool,
// and sets the same rate here.
//
// What is stored is an index into the list, not the rate, so the field is one
// byte and its zero, what a controller that was never asked holds, is the
// default. Pure and ungated, so the native build compiles it.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

// The rates, by stored index. Index 0 is the default: 9600, the factory rate
// of every Sabertooth the row covers (spec sheet 6.4). 115200 exists only on
// a 2x32. 2400 is not offered (operator, 2026-12-07): one 20 ms tick at 2400
// baud carries 4.8 B and the feet alone are 8 B, so it cannot keep the 50 Hz
// stream. A Sabertooth at 2400 is set to 9600 in DEScribe, or with its DIP
// switches or tool, and a stored or posted 2400 is refused like any other
// value outside the list.
inline constexpr uint32_t kSabertoothBauds[] = {9600, 19200, 38400, 115200};
inline constexpr uint8_t kSabertoothBaudCount =
    (uint8_t)(sizeof(kSabertoothBauds) / sizeof(kSabertoothBauds[0]));
inline constexpr uint8_t kSabertoothBaudDefault = 0;

// The word a stored index names, the rate in digits, or nullptr past the list.
// thread-safe: yes (pure).
constexpr const char* sabertoothBaudName(uint8_t stored) {
    return stored == 0   ? "9600"
           : stored == 1 ? "19200"
           : stored == 2 ? "38400"
           : stored == 3 ? "115200"
                         : nullptr;
}

// The rate a stored index names. A value past the list, which the Setting
// refuses and a load repairs, opens at the default rather than at nothing.
// thread-safe: yes (pure).
constexpr uint32_t sabertoothBaudRate(uint8_t stored) {
    return stored < kSabertoothBaudCount ? kSabertoothBauds[stored]
                                         : kSabertoothBauds[kSabertoothBaudDefault];
}

// The slowest rate the list offers: what the bus-time budget is held to
// (src/drivers/drive_backend_sabertooth.cpp).
constexpr uint32_t sabertoothBaudSlowest() {
    uint32_t slowest = kSabertoothBauds[0];
    for (uint8_t i = 1; i < kSabertoothBaudCount; ++i) {
        slowest = kSabertoothBauds[i] < slowest ? kSabertoothBauds[i] : slowest;
    }
    return slowest;
}

// The words and the rates are one list: each index's word is its rate.
constexpr bool sabertoothBaudWordsMatchRates() {
    for (uint8_t i = 0; i < kSabertoothBaudCount; ++i) {
        const char* word = sabertoothBaudName(i);
        if (word == nullptr) {
            return false;
        }
        uint32_t rate = 0;
        for (; *word != '\0'; ++word) {
            rate = rate * 10u + (uint32_t)(*word - '0');
        }
        if (rate != kSabertoothBauds[i]) {
            return false;
        }
    }
    return sabertoothBaudName(kSabertoothBaudCount) == nullptr;
}
static_assert(sabertoothBaudWordsMatchRates(),
              "a Sabertooth baud word does not spell its index's rate");
static_assert(kSabertoothBauds[kSabertoothBaudDefault] == 9600,
              "the default Sabertooth baud is the factory 9600 (#562)");
