// =============================================================================
// src/tasks/dome_rotation_member.cpp
//
// The Dome Rotation Component Member -> backend profile map, and the binding
// the Dome Rotation task reads. Contract and rationale:
// include/dome_rotation_member.h.
// =============================================================================

#include "dome_rotation_member.h"

#include <string.h>

#include "logging.h"

static const char* TAG = "DomeRotation";

// The one place in the firmware that maps a Dome Rotation product id to its
// backend profile row. A product is found by its row's own id
// (DomeRotationBackendProfile::id), so the table cannot name one product and
// point at another's row.
static constexpr const DomeRotationBackendProfile* kDomeRotationMemberRows[] = {
    &kDomeRotationBackend,
};
static constexpr size_t kDomeRotationMemberRowCount =
    sizeof(kDomeRotationMemberRows) / sizeof(kDomeRotationMemberRows[0]);

// The order is load-bearing: row 0 is the profile the Dome Rotation task sees
// before setup() binds, and the family's default (componentCategoryDefaultMember(),
// the first selectable row in docs/products.yaml), so it must be the ISDT ESC70.
static_assert(component_registry_detail::idEquals(kDomeRotationMemberRows[0]->id,
                                                  kIsdtEsc70RegistryId),
              "kDomeRotationMemberRows row 0 is the pre-bind default and must be the ISDT ESC70");

// Make a Dome Rotation row selectable in docs/products.yaml without adding its
// profile here and the build stops, rather than the row becoming a member a
// builder can pick and nothing can run.
static_assert(kDomeRotationMemberRowCount ==
                  componentCategorySelectableCount(COMPONENT_CATEGORY_DOME_ROTATION),
              "a selectable Dome Rotation member has no row in kDomeRotationMemberRows");

// Resolved once in setup(), before any task is created, and never reassigned.
// The pre-bind profile is the first table row, the family's default: `profile`
// is documented as never null.
static ActiveDomeRotationMember s_active = {nullptr, kDomeRotationMemberRows[0]};

void domeRotationBindMember(uint8_t storedMemberValue) {
    // componentResolveMember() has already substituted the default for a
    // stored value this image cannot drive -- 0, which names no part, or a
    // part of another family -- so the only way to reach the error below is a
    // registry row with no profile, which the static_assert above makes
    // unbuildable.
    s_active.part = componentResolveMember(COMPONENT_CATEGORY_DOME_ROTATION, storedMemberValue);
    if (s_active.part != nullptr) {
        for (size_t i = 0; i < kDomeRotationMemberRowCount; ++i) {
            if (strcmp(kDomeRotationMemberRows[i]->id, s_active.part->id) == 0) {
                s_active.profile = kDomeRotationMemberRows[i];
                return;
            }
        }
    }
    // Unreachable while the static_assert above holds. Said out loud rather
    // than left as a silent fallthrough: the symptom would otherwise be a dome
    // turned by the wrong product's start-up rule with nothing in the log.
    PA_LOG_ERROR(TAG, "dome rotation member %u has no backend row - falling back to %s",
                 (unsigned)storedMemberValue, s_active.profile->id);
}

const ActiveDomeRotationMember& domeRotationActiveMember() {
    return s_active;
}
