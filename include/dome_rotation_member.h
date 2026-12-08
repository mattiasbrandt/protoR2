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
    // The bound product's backend profile row. Never nullptr, before or after
    // binding: before binding it is the family's default, the ISDT ESC70's.
    const DomeRotationBackendProfile* profile;
};

// Bind the Dome Rotation member for this boot. `storedMemberValue` is the value
// stored at boot, never the live config value: a member saved while the droid
// is running takes effect at the next boot, exactly as a Component Toggle does
// (ADR 0027, ADR 0042).
//
// The SyRen 10 on packet serial binds only beside the Sabertooth as the Foot
// Drive, the one backend that carries its packet (#572); stored with any other
// Foot Drive, the boot binds the ISDT ESC70's row, the R/C pulse on the dome
// pin, and says so in the log.
//
// Called once, from setup(), before any task is created, and after the Foot
// Drive's binding (driveBindFootDriveMember()), which the rule above reads.
void domeRotationBindMember(uint8_t storedMemberValue);

// What setup() bound. Safe to read without a lock from any task: the binding
// is written once, before any task exists, and never moves again.
const ActiveDomeRotationMember& domeRotationActiveMember();

// Whether this boot bound the SyRen 10 on packet serial: the one spelling of
// that question for the seam's dispatch and for DriveTask, which carries the
// SyRen's packets on its wire. Always false on an image without the
// Sabertooth's Board Capability Gate, which links no SyRen at all. Read after
// setup() has bound; before binding it is false, as the default row is the
// ISDT ESC70's.
inline bool domeRotationBoundIsSyren() {
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
    return domeRotationActiveMember().profile == &kSyren10DomeRotationBackend;
#else
    return false;
#endif
}
