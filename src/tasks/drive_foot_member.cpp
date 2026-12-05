// =============================================================================
// src/tasks/drive_foot_member.cpp
//
// The Foot Drive Component Member -> drive backend map, and the binding
// DriveTask reads. Contract and rationale: include/drive_foot_member.h.
// =============================================================================

#include "drive_foot_member.h"

#include <string.h>

#include "logging.h"

static const char* TAG = "FootDrive";

// The one place in the firmware that maps a Foot Drive product id to a backend.
// A row exists only where this image links the backend, behind the same Board
// Capability Gate its registry row consults, so the table and the registry's
// selectable set are one condition.
struct FootDriveMemberBackend {
    const char* id;  // Component Registry row id
    const DriveBackend* backend;
};
static constexpr FootDriveMemberBackend kFootDriveMemberBackends[] = {
#if PA_CAP_DRIVE_BACKEND_HOVERBOARD
    {kHoverboardRegistryId, &kHoverboardDriveBackend},
#endif
#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
    {kFlipskyVescRegistryId, &kFlipskyVescPwmDriveBackend},
#endif
};

// The order is load-bearing: row 0 is the backend DriveTask and the readers see
// before setup() binds, and the family's default, so it must be the hoverboard.
// Unguarded on purpose: a board that drops the hoverboard gate has to choose a
// new default, and this is where the build says so.
static_assert(component_registry_detail::idEquals(kFootDriveMemberBackends[0].id,
                                                  kHoverboardRegistryId),
              "kFootDriveMemberBackends row 0 is the pre-bind default and must be the hoverboard");

// Add a selectable Foot Drive row to docs/products.yaml without linking its
// backend here and the build stops, rather than the row becoming a member a
// builder can pick and nothing can run.
//
// A backend added here is also a stack recipe edit the build does not catch:
// ReactionTask's arms in tools/task_stack_recipes.json stitch each row's
// currentReport function by name ('calls'), not the whole row, so a new row's
// currentReport is walked only once it is named there. DriveTask's arms stitch
// whole rows by table name, and need the new table added the same way.
static_assert(sizeof(kFootDriveMemberBackends) / sizeof(kFootDriveMemberBackends[0]) ==
                  componentCategorySelectableCount(COMPONENT_CATEGORY_FOOT_DRIVE),
              "a selectable Foot Drive member has no backend in kFootDriveMemberBackends");

// Resolved once in setup(), before any task is created, and never reassigned.
// The pre-bind backend is the first table row, the family's default (the
// hoverboard, componentCategoryDefaultMember()): `backend` is documented as
// never null.
static ActiveFootDriveMember s_active = {nullptr, kFootDriveMemberBackends[0].backend};

void driveBindFootDriveMember(uint8_t storedMemberValue) {
    // componentResolveMember() has already substituted the default for a
    // stored value this image cannot drive, so the only way to reach the error
    // below is a registry row with no backend -- which the static_assert above
    // makes unbuildable.
    s_active.part = componentResolveMember(COMPONENT_CATEGORY_FOOT_DRIVE, storedMemberValue);
    if (s_active.part != nullptr) {
        for (size_t i = 0; i < sizeof(kFootDriveMemberBackends) / sizeof(kFootDriveMemberBackends[0]);
             ++i) {
            if (strcmp(kFootDriveMemberBackends[i].id, s_active.part->id) == 0) {
                s_active.backend = kFootDriveMemberBackends[i].backend;
                return;
            }
        }
    }
    // Unreachable while the static_assert above holds. Said out loud rather
    // than left as a silent fallthrough: the symptom would otherwise be a droid
    // speaking the wrong protocol on its drive lane with nothing in the log.
    PA_LOG_ERROR(TAG, "foot drive member %u has no backend - falling back to %s",
                 (unsigned)storedMemberValue, s_active.backend->profile->id);
}

const ActiveFootDriveMember& driveActiveFootDriveMember() {
    return s_active;
}
