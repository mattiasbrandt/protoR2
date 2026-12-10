// =============================================================================
// src/tasks/dome_rotation_member.cpp
//
// The Dome Rotation Component Member -> backend profile map, and the binding
// the Dome Rotation task reads. Contract and rationale:
// include/dome_rotation_member.h.
// =============================================================================

#include "dome_rotation_member.h"

#include <string.h>

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
#include "drive_foot_member.h"  // driveActiveFootDriveMember() - bound just before this
#endif
#include "logging.h"

static const char* TAG = "DomeRotation";

// The one place in the firmware that maps a Dome Rotation product id to its
// backend profile row. A product is found by its row's own id
// (DomeRotationBackendProfile::id), so the table cannot name one product and
// point at another's row. A row exists only where this image links its
// backend, behind the same Board Capability Gate its registry row consults,
// so the table and the registry's selectable set are one condition.
//
// A member wired more than one way has one row per way, its default first
// (#607), as a Foot Drive reached over two protocols has
// (src/tasks/drive_foot_member.cpp): the bind picks among them by the
// components.domeRotation.protocol Setting. The SyRen 10's default is the
// shared wire, which every droid that stored it before the Setting existed
// was on.
static constexpr const DomeRotationBackendProfile* kDomeRotationMemberRows[] = {
    &kDomeRotationBackend,
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
    &kSyren10DomeRotationBackend,
    &kSyren10DomePinBackend,
#endif
};
static constexpr size_t kDomeRotationMemberRowCount =
    sizeof(kDomeRotationMemberRows) / sizeof(kDomeRotationMemberRows[0]);

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
// The bind matches the Setting's word against each row's protocol, so the two
// must be the same words: a drift would put a SyRen meant for the dome pin on
// the drive wire.
static_assert(component_registry_detail::idEquals(
                  kSyren10DomeRotationBackend.protocol,
                  domeRotationProtocolName((uint8_t)DomeRotationProtocol::DePacketSerial)),
              "the SyRen 10's shared-wire row does not speak the de_packet_serial word");
static_assert(component_registry_detail::idEquals(
                  kSyren10DomePinBackend.protocol,
                  domeRotationProtocolName((uint8_t)DomeRotationProtocol::RcPwm)),
              "the SyRen 10's dome-pin row does not speak the rc_pwm word");
#endif

// How many members the table drives: rows whose id no earlier row has. A
// member's second way of wiring is a second row, not a second member.
static constexpr size_t domeRotationMembersInTable() {
    size_t members = 0;
    for (size_t i = 0; i < kDomeRotationMemberRowCount; ++i) {
        bool seen = false;
        for (size_t j = 0; j < i; ++j) {
            seen = seen || component_registry_detail::idEquals(kDomeRotationMemberRows[j]->id,
                                                               kDomeRotationMemberRows[i]->id);
        }
        members += seen ? 0 : 1;
    }
    return members;
}

// The order is load-bearing: row 0 is the profile the Dome Rotation task sees
// before setup() binds, and the family's default (componentCategoryDefaultMember(),
// the first selectable row in docs/products.yaml), so it must be the ISDT ESC70.
static_assert(component_registry_detail::idEquals(kDomeRotationMemberRows[0]->id,
                                                  kIsdtEsc70RegistryId),
              "kDomeRotationMemberRows row 0 is the pre-bind default and must be the ISDT ESC70");

// Make a Dome Rotation row selectable in docs/products.yaml without adding its
// profile here and the build stops, rather than the row becoming a member a
// builder can pick and nothing can run.
static_assert(domeRotationMembersInTable() ==
                  componentCategorySelectableCount(COMPONENT_CATEGORY_DOME_ROTATION),
              "a selectable Dome Rotation member has no row in kDomeRotationMemberRows");

// Resolved once in setup(), before any task is created, and never reassigned.
// The pre-bind profile is the first table row, the family's default: `profile`
// is documented as never null.
static ActiveDomeRotationMember s_active = {nullptr, kDomeRotationMemberRows[0]};

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
// Why the last bind ran a stored shared-wire SyRen on the dome pin, Ok when it
// did not. Written by domeRotationBindMember() alone, beside s_active.
static SyrenSharedWire s_bootFallback = SyrenSharedWire::Ok;
#endif

// The member's row for the stored way of wiring it: its first row, or a later
// row of the same member that speaks the stored protocol. A stored protocol
// none of its rows speaks - the ISDT ESC70's case for every value - leaves the
// first. nullptr only for a part with no row at all.
static const DomeRotationBackendProfile* rowFor(const ComponentPartEntry& part,
                                                uint8_t storedProtocol) {
    const char* protocol = domeRotationProtocolName(storedProtocol);
    const DomeRotationBackendProfile* chosen = nullptr;
    for (size_t i = 0; i < kDomeRotationMemberRowCount; ++i) {
        const DomeRotationBackendProfile* row = kDomeRotationMemberRows[i];
        if (strcmp(row->id, part.id) != 0) {
            continue;
        }
        if (chosen == nullptr) {
            chosen = row;
        }
        if (protocol != nullptr && strcmp(row->protocol, protocol) == 0) {
            return row;
        }
    }
    return chosen;
}

void domeRotationBindMember(uint8_t storedMemberValue, uint8_t storedProtocol,
                            uint8_t storedSabertoothBaud) {
    // componentResolveMember() has already substituted the default for a
    // stored value this image cannot drive -- 0, which names no part, or a
    // part of another family -- so the only way to reach the error below is a
    // registry row with no profile, which the static_assert above makes
    // unbuildable.
    s_active.part = componentResolveMember(COMPONENT_CATEGORY_DOME_ROTATION, storedMemberValue);
    const DomeRotationBackendProfile* row =
        s_active.part != nullptr ? rowFor(*s_active.part, storedProtocol) : nullptr;
#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
    // Each bind starts with no fallback: a bind that runs what was stored
    // reports none, whatever an earlier one (a native test's) said.
    s_bootFallback = SyrenSharedWire::Ok;
    // The SyRen 10 on the shared wire is carried by the Sabertooth's send(),
    // and nothing else drains the dome packet mailbox (#577), and it hears
    // only up to kSyren10FastestBaud (#585). Where the pair rule
    // (syrenSharedWireVerdict()) says it would not work, its power would reach
    // nobody, so the boot runs it on the dome pin instead: the R/C pulse,
    // which a SyRen set to R/C mode answers, still named the SyRen 10 (#607).
    // The config door refuses or moves such a pair (configApply()); this is a
    // droid that reached it anyway, such as one whose stored Foot Drive this
    // image cannot drive or one stored at 115200 before the door refused it.
    // The stored Settings stay as they are (#612). Needs the Foot Drive bound
    // first, which setup() does. The rule is asked with the stored protocol,
    // which it reads as rowFor() does, so it judges the row bound here.
    if (row == &kSyren10DomeRotationBackend) {
        const ComponentPartEntry* feet = driveActiveFootDriveMember().part;
        s_bootFallback = syrenSharedWireVerdict(s_active.part->id, storedProtocol,
                                                feet != nullptr ? feet->id : nullptr,
                                                storedSabertoothBaud);
        switch (s_bootFallback) {
            case SyrenSharedWire::NoSabertooth:
                row = &kSyren10DomePinBackend;
                PA_LOG_WARN(TAG, "%s shares the %s's wire, and the Foot Drive is not one - running it on the dome pin, the R/C pulse",
                            kSyren10DomeRotationBackend.id, kSabertoothRegistryId);
                break;
            case SyrenSharedWire::BaudTooFast:
                row = &kSyren10DomePinBackend;
                PA_LOG_WARN(TAG, "%s shares the %s's wire at %lu baud, faster than the %lu it hears - running it on the dome pin, the R/C pulse",
                            kSyren10DomeRotationBackend.id, kSabertoothRegistryId,
                            (unsigned long)sabertoothBaudRate(storedSabertoothBaud),
                            (unsigned long)kSyren10FastestBaud);
                break;
            case SyrenSharedWire::Ok:
                break;
        }
    }
#else
    // Only the SyRen 10 on the Sabertooth's wire hears a baud, and this image
    // links neither.
    (void)storedSabertoothBaud;
#endif
    if (row != nullptr) {
        s_active.profile = row;
        return;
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

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
SyrenSharedWire domeRotationBootFallback() {
    return s_bootFallback;
}
#endif
