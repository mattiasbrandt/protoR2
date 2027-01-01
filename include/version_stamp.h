// =============================================================================
// include/version_stamp.h
//
// How long a version stamp can be. Role-free: both firmwares publish their
// version in /api/status (ADR 0072), from the one scheme
// tools/extract_version.py composes.
// =============================================================================
#pragma once

#include <stddef.h>

// The longest version stamp the version scheme composes, terminator included:
// fs-v<release-tag>-<count>-g<sha>[-dirty][+<branch-suffix>], e.g.
// fs-v1.0.0-alpha.1-837-g401530a+phase-v1.0.0 (43 chars). 128 leaves room for
// longer branch names on both ends. firmwareVersion comes from the same scheme
// (tools/extract_version.py), so it is held to the same bound.
constexpr size_t STATUS_VERSION_STAMP_MAX = 128;
