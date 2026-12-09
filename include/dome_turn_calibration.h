// =============================================================================
// include/dome_turn_calibration.h
//
// The Dome Bearing's calibration (#445), built from the stored dome config in
// one place: DomeRotationTask integrates and plans turns from it, and the route, the
// Console and the Sequence Coordinator ask whether it is complete from it. It
// lives apart from include/dome_bearing.h, which stays pure and knows nothing
// of the config store.
//
// The mapping is the bound Dome Rotation row's (#600), read here so every one
// of those readers asks the same question of the same product: a SyRen 10
// sharing the Sabertooth's wire has its bearing planned on its packet power
// and never judged by the Dome ESC pulse Settings, which it does not read. On
// the dome pin it maps the pulse, as a Dome ESC does (#607).
// =============================================================================
#pragma once

#include "config_store.h"          // DomeConfig
#include "dome_bearing.h"          // DomeTurnCalibration, domeTurnCalibrated()
#include "dome_rotation_member.h"  // domeRotationActiveMember() - the bound row's shareMapping

inline DomeTurnCalibration domeTurnCalibrationOf(const DomeConfig& cfg) {
    return {cfg.dome_neutral_us,   cfg.dome_min_pulse_us,  cfg.dome_max_pulse_us,
            cfg.dome_full_turn_ms, cfg.dome_full_turn_pct, cfg.dome_positive_turn,
            cfg.dome_smallest_turn_us, domeRotationActiveMember().profile->shareMapping};
}
