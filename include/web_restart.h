// =============================================================================
// include/web_restart.h
//
// The one way a route restarts the controller. Role-free: the shared firmware
// upload handler (src/web/api_upload.cpp) calls it on both firmwares, and each
// firmware defines it - the body in its SafetyMonitor (src/tasks/safety.cpp),
// the dome in its owner loop (ADR 0072).
// =============================================================================
#pragma once

#include <stdint.h>

// Arms an operator-requested restart, delayMs from now. Operator-initiated
// callers only (ADR 0032): a network fault never restarts the controller.
void requestSystemRestart(uint32_t delayMs);
