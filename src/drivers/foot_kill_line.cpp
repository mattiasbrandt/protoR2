// =============================================================================
// src/drivers/foot_kill_line.cpp
//
// The Foot Kill Line's pin: claimed in setup(), written by DriveTask, and
// forced low by the FailsafeGate latch hook (on a latch or a radio loss). The
// rule it carries, what it covers and what it cannot, is
// include/foot_kill_line.h.
// =============================================================================

#include "foot_kill_line.h"

#if PA_CAP_FOOT_KILL_LINE

#include <Arduino.h>
#include <driver/gpio.h>
#include <esp32-hal-periman.h>
#include <soc/gpio_struct.h>  // GPIO, the GPIO register block

#include "drive_backend.h"      // kFlipskyVescRegistryId, kSabertoothRegistryId
#include "drive_foot_member.h"
#include "failsafe_gate.h"      // failsafeSetLatchHook()
#include "logging.h"

static const char* TAG = "FootKill";

// The line serves only these two members (footKillLineServesMember()): a board
// with the pin and neither backend would claim it for a member it can never bind.
static_assert(PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC || PA_CAP_DRIVE_BACKEND_SABERTOOTH,
              "PA_CAP_FOOT_KILL_LINE on a board with no Foot Drive the line serves");

// The member check spells the registry ids as literals so the native build can
// prove it (include/foot_kill_line.h). Each id is held to it here, under its
// own gate: a board with only one of the two backends declares only that id.
#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
static_assert(footKillLineServesMember(kFlipskyVescRegistryId),
              "the Foot Kill Line no longer names the Flipsky Mini V6 MK5's registry id");
#endif
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
static_assert(footKillLineServesMember(kSabertoothRegistryId),
              "the Foot Kill Line no longer names the Sabertooth's registry id");
#endif

static constexpr gpio_num_t kKillGpio = static_cast<gpio_num_t>(PIN_FOOT_KILL);

// Written once in setup(), before any task exists, and never again: DriveTask
// and the latch hook read it without a lock.
static bool s_owned = false;

// The runtime write: one store to the GPIO block's write-1-to-set or
// write-1-to-clear register for pins 32 and up, the same store ESP-IDF's
// gpio_ll_set_level() makes (hal/esp32p4/include/hal/gpio_ll.h), not
// gpio_set_level(). Both runtime writers run with robotStateMux held, one of
// them on the real-time path, and gpio_set_level()'s pin check carries an
// ESP_LOGE branch that would put the whole log and printf chain on every task
// that can latch an estop (the stack walk counts it, reachable or not). The
// pin was validated once, in footKillLineBegin(), so the check has nothing to
// add. gpio_ll.h itself is not included: one of its other inline functions
// does not compile under this project's -Werror=missing-field-initializers.
static_assert(PIN_FOOT_KILL >= 32 && PIN_FOOT_KILL < 64,
              "writeLine() addresses the out1 registers, which hold GPIO 32-63");
static inline void writeLine(bool high) {
    const uint32_t bit = 1UL << (PIN_FOOT_KILL - 32);
    if (high) {
        GPIO.out1_w1ts.val = bit;
    } else {
        GPIO.out1_w1tc.val = bit;
    }
}

void footKillLineBegin() {
    // The member, not the backend row (footKillLineServesMember()).
    const ComponentPartEntry* part = driveActiveFootDriveMember().part;
    if (part == nullptr || !footKillLineServesMember(part->id)) {
        return;
    }

    // The order is the point. The output latch is set low BEFORE the driver is
    // enabled, so the pad goes from undriven straight to low and never shows a
    // high edge a controller could read as "driving allowed".
    //
    // gpio_set_level() fails only for a pin that is not a valid output
    // (ESP_ERR_INVALID_ARG, with a log). Checked once here; the runtime writes
    // then go through writeLine(), a register store with no check and no log.
    esp_err_t latchErr = gpio_set_level(kKillGpio, 0);
    if (latchErr != ESP_OK) {
        PA_LOG_ERROR(TAG, "kill line GPIO %d is not an output (0x%x) - line not driven",
                     (int)PIN_FOOT_KILL, (unsigned)latchErr);
        return;
    }
    // pinMode() returns nothing: a failed gpio_config() or peripheral-manager
    // claim only logs. The pin is ours only if the manager now records it as
    // a GPIO, so that is what is checked.
    pinMode(PIN_FOOT_KILL, OUTPUT);
    if (perimanGetPinBus(PIN_FOOT_KILL, ESP32_BUS_TYPE_GPIO) == nullptr) {
        PA_LOG_ERROR(TAG, "kill line GPIO %d could not be claimed as an output - line not driven",
                     (int)PIN_FOOT_KILL);
        return;
    }
    s_owned = true;
    // Registered only when the pin is ours, so the gate never calls into a
    // line nobody claimed. Before any task exists, as the hook requires.
    failsafeSetLatchHook(footKillLineForceLow);
    PA_LOG_INFO(TAG, "kill line on GPIO %d held low until the drive path is up",
                (int)PIN_FOOT_KILL);
}

void footKillLineDrive(bool drivePathUp, bool estopLatched, bool failsafeActive) {
    if (!s_owned) {
        return;
    }
    // Written every tick rather than on change: the same cost, and a level
    // something else disturbed is put back within one tick.
    writeLine(footKillLineHigh(drivePathUp, estopLatched, failsafeActive));
}

void footKillLineForceLow() {
    if (!s_owned) {
        return;
    }
    writeLine(false);
}

#endif  // PA_CAP_FOOT_KILL_LINE
