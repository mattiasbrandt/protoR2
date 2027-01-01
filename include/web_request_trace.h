// =============================================================================
// include/web_request_trace.h
//
// What the request admission layer (src/web/web_admission_psychic.cpp) records
// for the diagnostics builds, and nothing else. Role-free: the admission layer
// is shared by both firmwares (ADR 0072), and each gates these on its own Build
// Feature Flags.
//
// - PA_HEAP_PROFILE=1: the profiler's bounded request-lifecycle trace, defined
//   by the body's profiler (src/web/api_profiler.cpp, include/api_profiler.h).
//   Off, the two calls are inline no-ops and cost nothing at the call site.
// - PA_ADMISSION_TRACE=1: the admission event ring the decisions record into,
//   served by GET /api/admission/trace (include/api_admission_trace.h).
//
// The dome builds with both flags at 0 until it has diagnostics builds of its
// own.
// =============================================================================
#pragma once

#include <stdint.h>

#include "web_admission_event_ring.h"

#if PA_HEAP_PROFILE

// Bounded request lifecycle trace. The token is an opaque ring index used only
// to finish the same entry after the handler returns. The profiler owns its
// timestamp reads so a disabled hook cannot leave millis() work at the caller.
uint8_t profilerRequestStarted(const char* path);
void profilerRequestFinished(uint8_t token);

#else

inline uint8_t profilerRequestStarted(const char*) { return 0; }
inline void profilerRequestFinished(uint8_t) {}

#endif  // PA_HEAP_PROFILE

#if PA_ADMISSION_TRACE

// The one ring the admission layers record into. Exposed rather than hidden
// behind a record wrapper because the device hookup already holds every value
// an entry needs, and routing it through a second function would only add a
// call on the path this trace exists to keep cheap.
WebAdmissionTrace* webAdmissionTraceInstance();

#endif  // PA_ADMISSION_TRACE
