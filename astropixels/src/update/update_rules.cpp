// =============================================================================
// astropixels/src/update/update_rules.cpp
//
// The update and Go back rules (update_rules.h).
// =============================================================================

#include "update_rules.h"

DomeProof domeProofStep(const DomeProofInputs& in) {
    if (in.running != DomeSlotState::kPending) {
        return DomeProof::kNothingToProve;
    }
    if ((in.startFaults & kDomeStartFaultsAll) != 0) {
        return DomeProof::kHeld;
    }
    if (!in.loopStarted || in.loopMs < kDomeProofMs) {
        return DomeProof::kWaiting;
    }
    return DomeProof::kProven;
}

const char* domeUpdateStateWord(DomeSlotState running) {
    switch (running) {
        case DomeSlotState::kPending:
            return "pending";
        case DomeSlotState::kValid:
            return "proven";
        default:
            return "unknown";
    }
}

DomeRevert domeRevertDecide(const DomeRevertInputs& in) {
    if (in.updateRunning) {
        return DomeRevert::kBusy;
    }
    const bool vouched = in.other == DomeSlotState::kValid || in.other == DomeSlotState::kUndefined;
    if (!vouched || !in.otherIntact || in.otherFirmware != ImageFirmware::kProtor2Astropixels) {
        return DomeRevert::kNoPreviousVersion;
    }
    return in.running == DomeSlotState::kPending ? DomeRevert::kRollBack : DomeRevert::kBootOther;
}
