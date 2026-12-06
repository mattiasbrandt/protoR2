// =============================================================================
// include/drive_foot_member.h
//
// The Foot Drive Component Member and the member -> drive backend map (#543,
// ADR 0042). One question, asked from DriveTask and from the readers beside
// it: which of the drive backends this image links runs the Foot Drive the
// builder picked.
//
// The same shape as the Sound member (include/audio_sound_member.h), and bound
// in setup() for the same reasons: the answer is a table lookup, a status
// surface needs it whether or not DriveTask was created, and a pointer written
// once before any task exists is safe to read from every task without a lock.
//
// DriveTask (src/tasks/drive.cpp) stays the shell: it owns the tick, the cap,
// the zero frames and the estop path, and calls the bound backend's row
// instead of choosing one.
//
// Defined in src/tasks/drive_foot_member.cpp, which the native build compiles
// (platformio.ini [env:native] build_src_filter) so the resolution is provable
// without hardware.
// =============================================================================
#pragma once

#include <stdint.h>

#include "component_registry.h"
#include "drive_backend.h"

// -----------------------------------------------------------------------------
// FootDriveProtocol  --  which Component Protocol a Foot Drive member that
// speaks more than one is driven over (#544).
//
// The Flipsky Mini V6 MK5 is one product reached two ways: an R/C pulse per
// foot, or VESC UART to ESC 1 with ESC 2 behind it on CAN. A protocol choice
// changes the driver, not the product (GLOSSARY.md "Component Protocol"), so
// it is not a second registry row: it is the components.footDrive.protocol
// Setting, boot-latched like the member. A member with one backend, the
// hoverboard or the Sabertooth 2x32 (#571), ignores it. The value's word is the protocol id the backend's
// profile carries, so the Setting, the profile and the log say one word.
// -----------------------------------------------------------------------------
enum class FootDriveProtocol : uint8_t {
    RcPwm = 0,     // "rc_pwm", the default: the protocol built first (#543)
    VescUart = 1,  // "vesc_uart" (#544)
};
inline constexpr uint8_t kFootDriveProtocolCount = 2;

// The protocol id a stored value names, or nullptr for a value no protocol
// has. thread-safe: yes (pure).
constexpr const char* footDriveProtocolName(uint8_t value) {
    return value == (uint8_t)FootDriveProtocol::RcPwm      ? "rc_pwm"
           : value == (uint8_t)FootDriveProtocol::VescUart ? "vesc_uart"
                                                           : nullptr;
}

// -----------------------------------------------------------------------------
// ActiveFootDriveMember  --  what this boot runs the Foot Drive family on.
// -----------------------------------------------------------------------------
struct ActiveFootDriveMember {
    // The Component Registry row the stored value resolved to, or nullptr
    // before setup() binds. componentResolveMember() substitutes the build
    // default for a value this image cannot drive -- a Flipsky Mini V6 MK5 stored on a
    // board without its Board Capability Gate included -- so after binding this
    // is nullptr only where the image carries no selectable Foot Drive at all,
    // which the static_assert in src/tasks/drive_foot_member.cpp makes
    // unbuildable.
    const ComponentPartEntry* part;
    // The backend that runs it. Never nullptr, before or after binding: before
    // binding it is the family's default, the hoverboard.
    const DriveBackend* backend;
};

// Bind the Foot Drive member for this boot. `storedMemberValue` and
// `storedProtocol` are the values stored at boot, never the live config
// values: a member or protocol saved while the droid is running takes effect
// at the next boot, exactly as a Component Toggle does (ADR 0027, ADR 0042).
// `storedProtocol` picks among the member's backends by protocol id; a value
// none of them speaks -- any value, for a member with one backend -- binds the
// member's first backend, its default.
//
// Called once, from setup(), before any task is created.
void driveBindFootDriveMember(uint8_t storedMemberValue, uint8_t storedProtocol);

// What setup() bound. Safe to read without a lock from any task: the binding
// is written once, before any task exists, and never moves again.
const ActiveFootDriveMember& driveActiveFootDriveMember();
