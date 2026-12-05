// =============================================================================
// src/drivers/foot_kill_line.cpp
//
// The Foot Kill Line's pin: claimed in setup(), written by DriveTask. The rule
// it carries, and why, is include/foot_kill_line.h.
// =============================================================================

#include "foot_kill_line.h"

#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC

#include <Arduino.h>
#include <driver/gpio.h>
#include <string.h>

#include "drive_backend.h"      // kFlipskyVescRegistryId
#include "drive_foot_member.h"
#include "logging.h"

static const char* TAG = "FootKill";

// Written once in setup(), before any task exists, and never again: DriveTask
// reads it without a lock.
static bool s_owned = false;

void footKillLineBegin() {
    // The member, not the backend row: the Flipsky Mini V6 MK5 is one member
    // whether its feet are fed R/C pulses or UART frames, and the line is the
    // same wire in both modes (#533).
    const ComponentPartEntry* part = driveActiveFootDriveMember().part;
    if (part == nullptr || strcmp(part->id, kFlipskyVescRegistryId) != 0) {
        return;
    }

    // The order is the point. The output latch is set low BEFORE the driver is
    // enabled, so the pad goes from floating straight to low and never shows a
    // high edge the ESCs could read as "driving allowed". gpio_set_level() is
    // used for the latch because the core's digitalWrite() refuses a pin that
    // pinMode() has not registered yet; the digitalWrite() after pinMode() is
    // the same low again, through the path DriveTask then uses every tick.
    gpio_set_level(static_cast<gpio_num_t>(PIN_FOOT_KILL), 0);
    pinMode(PIN_FOOT_KILL, OUTPUT);
    digitalWrite(PIN_FOOT_KILL, LOW);
    s_owned = true;
    PA_LOG_INFO(TAG, "kill line on GPIO %d held low until the drive path is up",
                (int)PIN_FOOT_KILL);
}

void footKillLineDrive(bool estopLatched) {
    if (!s_owned) {
        return;
    }
    // Written every tick rather than on change: the same cost, and a level
    // something else disturbed is put back within one tick.
    digitalWrite(PIN_FOOT_KILL, footKillLineHigh(true, estopLatched) ? HIGH : LOW);
}

#endif  // PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
