// =============================================================================
// include/dome_rotation_member.h
//
// The Dome Rotation Component Member and the member -> backend profile map
// (#579). One question, asked from the Dome Rotation task and any reader beside
// it: which Dome Rotation product's row this boot runs.
//
// The same shape as the Foot Drive's (include/drive_foot_member.h), and bound
// in setup() for the same reasons: the answer is a table lookup, and a pointer
// written once before any task exists is safe to read from every task without
// a lock.
//
// The Dome Rotation task (src/tasks/dome_rotation_task.cpp) stays the shell:
// the silence stop, the estop, radio-hold and Sleep Mode stops, the speed
// limit and the Dome Bearing are its own, and what is particular to a product is read from
// the bound row (include/dome_rotation_backend.h).
//
// Defined in src/tasks/dome_rotation_member.cpp, which the native build
// compiles (platformio.ini [env:native] build_src_filter) so the resolution is
// provable without hardware.
// =============================================================================
#pragma once

#include <stdint.h>

#include "component_registry.h"
#include "dome_rotation_backend.h"

// -----------------------------------------------------------------------------
// DomeRotationProtocol  --  how a Dome Rotation member that is wired more than
// one way is reached (#607).
//
// The SyRen 10 is one product wired two ways (operator, 2026-12-09): sharing
// the Sabertooth's wire at address 129, or on the dome pin like any R/C speed
// controller. Which way changes the driver, not the product (GLOSSARY.md
// "Component Protocol"), so it is not a second registry row: it is the
// components.domeRotation.protocol Setting, boot-latched like the member, the
// shape of the Foot Drive's (include/drive_foot_member.h FootDriveProtocol).
// The ISDT ESC70, reached one way, ignores it. The value's word is the
// protocol id the backend row carries, so the Setting, the row and the log say
// one word.
//
// The shared wire is 0, the default, on purpose: a droid that stored the SyRen
// 10 before this Setting existed has no value for it and was on the shared
// wire, and it boots that way still.
// -----------------------------------------------------------------------------
enum class DomeRotationProtocol : uint8_t {
    DePacketSerial = 0,  // "de_packet_serial", the default: sharing the Sabertooth's wire (#572)
    RcPwm = 1,           // "rc_pwm": its own signal wire on the dome pin (#607)
};
inline constexpr uint8_t kDomeRotationProtocolCount = 2;

// The protocol id a stored value names, or nullptr for a value no protocol
// has. thread-safe: yes (pure).
constexpr const char* domeRotationProtocolName(uint8_t value) {
    return value == (uint8_t)DomeRotationProtocol::DePacketSerial ? "de_packet_serial"
           : value == (uint8_t)DomeRotationProtocol::RcPwm        ? "rc_pwm"
                                                                  : nullptr;
}

// -----------------------------------------------------------------------------
// ActiveDomeRotationMember  --  what this boot turns the dome with.
// -----------------------------------------------------------------------------
struct ActiveDomeRotationMember {
    // The Component Registry row the stored value resolved to, or nullptr
    // before setup() binds. componentResolveMember() substitutes the family's
    // default, the ISDT ESC70, for a value this image cannot drive, so after
    // binding this is nullptr only where the image carries no selectable Dome
    // Rotation product at all, which the static_assert in
    // src/tasks/dome_rotation_member.cpp makes unbuildable.
    const ComponentPartEntry* part;
    // The bound product's backend profile row, for the way it is wired: the
    // SyRen 10 has two (include/dome_rotation_backend.h). Never nullptr, before
    // or after binding: before binding it is the family's default, the ISDT
    // ESC70's.
    const DomeRotationBackendProfile* profile;
};

// Bind the Dome Rotation member for this boot. `storedMemberValue` and
// `storedProtocol` are the values stored at boot, never the live config
// values: a member or a way of wiring it saved while the droid is running
// takes effect at the next boot, exactly as a Component Toggle does (ADR 0027,
// ADR 0042).
//
// The SyRen 10 sharing the Sabertooth's wire binds only beside the Sabertooth
// as the Foot Drive, the one backend that carries its packet (#572). Stored
// that way with any other Foot Drive - a droid the config door's move to the
// dome pin did not reach, such as one whose stored Foot Drive this image
// cannot drive - the boot binds the SyRen 10 on the dome pin instead, the R/C
// pulse, still named the SyRen 10 (#607), and says so in the log.
//
// Called once, from setup(), before any task is created, and after the Foot
// Drive's binding (driveBindFootDriveMember()), which the rule above reads.
void domeRotationBindMember(uint8_t storedMemberValue, uint8_t storedProtocol);

// What setup() bound. Safe to read without a lock from any task: the binding
// is written once, before any task exists, and never moves again.
const ActiveDomeRotationMember& domeRotationActiveMember();

// Whether this boot bound the SyRen 10 sharing the Sabertooth's wire: the one
// spelling of "is a SyRen on the drive wire" for the seam's dispatch, for
// DriveTask, which carries the SyRen's packets on its wire and its stops with
// the Foot Drive off, and for the radio hold of the Foot Kill Line
// (domeHeldByKillLine(), #602, #603). True only for the shared wire: a SyRen
// 10 on the dome pin is the R/C pulse's row, and false here, so it gets no
// drive-wire stops, no kill-line hold and no radio-hold refusal (#607).
// Always false on an image without the Sabertooth's Board Capability Gate,
// which links no SyRen at all. Read after setup() has bound; before binding it
// is false, as the default row is the ISDT ESC70's.
inline bool domeRotationBoundIsSyren() {
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
    return domeRotationActiveMember().profile == &kSyren10DomeRotationBackend;
#else
    return false;
#endif
}
