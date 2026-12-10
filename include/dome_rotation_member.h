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
#include "sabertooth_baud.h"  // sabertoothBaudRate() - the rate the pair rule weighs
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
#include "drive_backend.h"  // kSabertoothRegistryId - the Foot Drive the pair rule needs
#endif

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
// A new protocol word must also be read by syrenSharedWireVerdict(): its
// "a value no protocol has is the shared wire" matches rowFor() only while
// these two are the only words.
inline constexpr uint8_t kDomeRotationProtocolCount = 2;

// The protocol id a stored value names, or nullptr for a value no protocol
// has. thread-safe: yes (pure).
constexpr const char* domeRotationProtocolName(uint8_t value) {
    return value == (uint8_t)DomeRotationProtocol::DePacketSerial ? "de_packet_serial"
           : value == (uint8_t)DomeRotationProtocol::RcPwm        ? "rc_pwm"
                                                                  : nullptr;
}

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
// -----------------------------------------------------------------------------
// The SyRen 10 on the Sabertooth's wire  --  the one rule for the pair (#612).
//
// A SyRen 10 sharing the Sabertooth's wire works only beside the Sabertooth as
// the Foot Drive, whose send() is the one thing that carries its packet (#565,
// #577), and only at a rate it hears: it autobauds at 2400, 9600, 19200 or
// 38400 (spec sheet 6.4), and of the droid's products only a 2x32 runs
// 115200, where the SyRen never bauds and the dome never answers (#585). Both
// the boot (domeRotationBindMember()) and the config door (configApply()) ask
// this one rule. It says why a pair fails; each caller picks what happens and
// the words: the boot runs the SyRen on the dome pin, the door refuses or
// moves it there.
// -----------------------------------------------------------------------------

// The fastest rate a SyRen 10 hears (spec sheet 6.4).
inline constexpr uint32_t kSyren10FastestBaud = 38400;

enum class SyrenSharedWire : uint8_t {
    Ok = 0,            // not a SyRen on the shared wire, or one that works there
    NoSabertooth = 1,  // on the shared wire, and the Foot Drive is not the Sabertooth
    BaudTooFast = 2,   // beside the Sabertooth, at a rate above kSyren10FastestBaud
};

// Judge a pair from the Dome Rotation member's id and stored protocol, the
// Foot Drive member's id and the stored footDriveBaud index (an index into
// kSabertoothBauds, read through sabertoothBaudRate() as DriveTask opens the
// UART). An id is nullptr where there is no member. The shared wire is the
// protocol the bind reads it as: de_packet_serial, or a stored value no
// protocol has, which leaves the SyRen its first row, the shared wire
// (src/tasks/dome_rotation_member.cpp rowFor()). No Sabertooth is judged
// before the rate. thread-safe: yes (pure; reads no RobotState, takes no lock,
// allocates nothing).
constexpr SyrenSharedWire syrenSharedWireVerdict(const char* domeRotationId,
                                                 uint8_t domeRotationProtocol,
                                                 const char* footDriveId,
                                                 uint8_t storedSabertoothBaud) {
    const bool sharesWire =
        domeRotationId != nullptr &&
        component_registry_detail::idEquals(domeRotationId, kSyren10RegistryId) &&
        (domeRotationProtocol == (uint8_t)DomeRotationProtocol::DePacketSerial ||
         domeRotationProtocolName(domeRotationProtocol) == nullptr);
    if (!sharesWire) {
        return SyrenSharedWire::Ok;
    }
    if (footDriveId == nullptr ||
        !component_registry_detail::idEquals(footDriveId, kSabertoothRegistryId)) {
        return SyrenSharedWire::NoSabertooth;
    }
    return sabertoothBaudRate(storedSabertoothBaud) > kSyren10FastestBaud
               ? SyrenSharedWire::BaudTooFast
               : SyrenSharedWire::Ok;
}

// The word each failing verdict goes out under on GET /api/config
// (components.domeRotation.fallback and activeFallback, #614), indexed by
// SyrenSharedWire; nullptr for ok, which reports nothing. A page words a
// fallback from these, never from the droid's log line, and
// tools/check_setting_words.py fails when one has no words in the browser's
// words table (data/web_api.js), so none reaches Configuration bare.
inline constexpr const char* kSyrenSharedWireWords[] = {
    nullptr,
    "no_sabertooth",
    "baud_too_fast",
};
static_assert(sizeof(kSyrenSharedWireWords) / sizeof(kSyrenSharedWireWords[0]) ==
                  (size_t)SyrenSharedWire::BaudTooFast + 1,
              "every SyrenSharedWire verdict needs its word in kSyrenSharedWireWords");

// A verdict's word, or nullptr for ok. thread-safe: yes (pure).
constexpr const char* syrenSharedWireWord(SyrenSharedWire verdict) {
    return kSyrenSharedWireWords[(size_t)verdict];
}
#endif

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
// The SyRen 10 sharing the Sabertooth's wire binds only where
// syrenSharedWireVerdict() above answers ok: beside the Sabertooth as the
// Foot Drive, the one backend that carries its packet (#572), at a baud the
// SyRen hears (#585). Stored that way otherwise - a droid the config door did
// not reach, such as one whose stored Foot Drive this image cannot drive, or
// one that stored the pair at 115200 before the door refused it - the boot
// binds the SyRen 10 on the dome pin instead, the R/C pulse, still named the
// SyRen 10 (#607), and the log says which of the two it was (#612), and
// domeRotationBootFallback() keeps it (#614). The stored Settings are not
// touched. `storedSabertoothBaud` is the stored
// footDriveBaud index, which only that rule reads.
//
// Called once, from setup(), before any task is created, and after the Foot
// Drive's binding (driveBindFootDriveMember()), which the rule reads.
void domeRotationBindMember(uint8_t storedMemberValue, uint8_t storedProtocol,
                            uint8_t storedSabertoothBaud);

// What setup() bound. Safe to read without a lock from any task: the binding
// is written once, before any task exists, and never moves again.
const ActiveDomeRotationMember& domeRotationActiveMember();

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
// Why setup() bound the SyRen 10 on the dome pin though it was stored sharing
// the Sabertooth's wire: the pair rule's verdict as the bind took it, kept so
// GET /api/config reports it without judging the boot again (#614). Ok when
// the boot ran what was stored, and before binding. Safe to read without a
// lock from any task, as domeRotationActiveMember() is.
SyrenSharedWire domeRotationBootFallback();
#endif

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
