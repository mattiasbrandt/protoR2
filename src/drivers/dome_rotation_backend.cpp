// =============================================================================
// src/drivers/dome_rotation_backend.cpp
//
// The Dome Rotation backend seam's dispatch (include/dome_rotation_backend.h):
// each seam call runs the backend of the row setup() bound
// (include/dome_rotation_member.h, #579), so the start-up rule a log names and
// the one the wire waits out are the same product's (#572).
//
// Direct calls on purpose, not a table of function pointers: the stack walker
// follows a direct call from the Dome Rotation task into each backend without
// a hand-written stitch (tools/task_stack_recipes.json), and a branch on a
// pointer written once before the task exists costs nothing on its loop.
// =============================================================================

#include "dome_rotation_backend.h"

#include <math.h>

#include "dome_rotation_member.h"

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
// True when the boot bound the SyRen 10. An image without its gate links no
// SyRen code, and every call below goes to the Dome ESC.
static inline bool boundSyren() {
    return domeRotationActiveMember().profile == &kSyren10DomeRotationBackend;
}
#endif

void domeRotationBackendStart(const DomeConfig& cfg) {
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
    if (boundSyren()) {
        domeSyrenStart();
        return;
    }
#endif
    domeRcPwmStart(cfg);
}

DomeRotationOutput domeRotationBackendWrite(const DomeConfig& cfg, float speed,
                                            uint8_t speedLimitPct) {
    // A speed that is not a number is a stop, for every backend: the SyRen's
    // power is a cast of it, and a cast of NaN or infinity to int16_t is
    // undefined.
    if (!isfinite(speed)) {
        speed = 0.0f;
    }
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
    if (boundSyren()) {
        return domeSyrenWrite(speed, speedLimitPct);
    }
#endif
    return domeRcPwmWrite(cfg, speed, speedLimitPct);
}

DomeRotationOutput domeRotationBackendStop(const DomeConfig& cfg) {
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
    if (boundSyren()) {
        return domeSyrenStop();
    }
#endif
    return domeRcPwmStop(cfg);
}

void domeRotationBackendHold() {
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
    if (boundSyren()) {
        domeSyrenHold();
    }
#endif
    // A Dome ESC: the LEDC channel repeats the last pulse on its own.
}
