// =============================================================================
// include/api_admission_trace.h
//
// HTTP ENDPOINT: GET /api/admission/trace -- readback for the admission event
// ring (include/web_admission_event_ring.h), on the WebRequest seam (ADR 0021).
// Independent of admission policy (include/web_admission.h) and event storage;
// this module provides only the HTTP interface.
//
// Present only on builds with PA_ADMISSION_TRACE, like /api/profiler is present
// only with PA_HEAP_PROFILE. Absent means 404, which is what a harness should
// treat as "this build cannot answer the question" rather than as an empty
// profile.
// =============================================================================
#pragma once

#include "web_admission_event_ring.h"
#include "web_request_trace.h"  // webAdmissionTraceInstance()

#if PA_ADMISSION_TRACE

#include "web_request.h"

//   GET /api/admission/trace           -- the whole ring, oldest row first
//   GET /api/admission/trace?clear=1   -- the same, then arm for the next run
void handleAdmissionTraceGet(WebRequest& req);

#endif  // PA_ADMISSION_TRACE
