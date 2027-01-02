// =============================================================================
// astropixels/src/health/health_routes.h
//
// The dome's health routes on the device (#640), over the pure answers in
// detail.h:
//
//   GET /api/health          the body's HealthSnapshot keys that apply
//   GET /api/health/detail   every group, chunked; on the Diagnostic Floor
//                            (src/web/web_admission.cpp webPathIsDiagnostic())
// =============================================================================
#pragma once

#include "web_request.h"

void domeHandleHealthGet(WebRequest& req);
void domeHandleHealthDetailGet(WebRequest& req);
