// =============================================================================
// astropixels/src/servo/boot_release.h
//
// Nothing moves at start (ADR 0072 point 6). Before any other I2C write, every
// PCA9685 servo controller the dome might have is told to let go of all
// sixteen outputs at once: ALL_LED_OFF_H = full-OFF (spec sheet 6.3). A
// controller keeps driving whatever its last session left it after a restart
// of the ESP32 (src/drivers/pca9685.cpp's bring-up, on the body, writes the
// same register first for the same reason), so a dome that restarts mid-move,
// or after a watchdog reset, would otherwise hold that pulse.
//
// Below the servo seam (include/servo_backend.h): the release list is data and
// names no part. An address is logged, because the log is not the seam.
//
// The release list is the union of three sources, each address once:
//   - the default controller list (this droid's two, at 0x40 and 0x41);
//   - the stored controller list;
//   - every address ever stored (the everFitted set), so a board that is wired
//     but missing from the stored list, or stored at the wrong address, is
//     still released after a restart.
// The stored list and the everFitted set arrive with the settings store; until
// then setup() passes them empty. 0x70-0x73 are never in the list: 0x70 is LED
// All Call, which every PCA9685 answers from power-up (pca9685AddressUsable()).
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

// One servo controller as a list names it.
struct DomeServoController {
    const char* name;
    uint8_t address;
};

// The default controller list: this droid's two PCA9685 boards. A starting
// suggestion, not a rule (ADR 0072 point 12): a dome with one or none is
// complete, and any part may sit on any output of either.
constexpr DomeServoController kDomeDefaultControllers[] = {
    {"Controller 1", 0x40},
    {"Controller 2", 0x41},
};
constexpr size_t kDomeDefaultControllerCount =
    sizeof(kDomeDefaultControllers) / sizeof(kDomeDefaultControllers[0]);

// One address the release writes. name is null for an address that is only
// in the everFitted set: it is released without a line.
struct DomeReleaseEntry {
    const char* name;
    uint8_t address;
};

// Every address a PCA9685 can be strapped to, 0x40-0x7F, less the four
// reserved ones: the most a release list can hold.
constexpr size_t kDomeReleaseListMax = 60;

// The union of the three sources into out, in that order, each usable address
// once; the first source that names an address gives its name. Returns how
// many entries were written, at most outCapacity.
size_t domeBootReleaseList(const DomeServoController* defaults, size_t defaultCount,
                           const DomeServoController* stored, size_t storedCount,
                           const uint8_t* everFitted, size_t everFittedCount,
                           DomeReleaseEntry* out, size_t outCapacity);

// The bus as the release needs it: one register write to one address, true
// when the controller acknowledged it.
using DomeI2cWriteRegister = bool (*)(uint8_t address, uint8_t reg, uint8_t value);

// Lets go of every output on every entry, in list order, one write each, and
// logs one line per named entry. A controller that does not answer is logged
// and skipped, never retried and never a reason to stop: a missing controller
// does not stop the boot. Returns how many answered.
size_t domeBootRelease(const DomeReleaseEntry* list, size_t count, DomeI2cWriteRegister write);
