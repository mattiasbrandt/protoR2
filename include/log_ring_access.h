// =============================================================================
// include/log_ring_access.h
//
// Reads of the Log Ring (include/log_buffer.h) for whoever serves it. Role-free:
// GET /api/logs (src/web/api_logs.cpp) is shared by both firmwares, and each
// firmware defines these beside its own ring - the body in src/main.cpp and
// src/web/web_server.cpp, the dome in its own log glue (ADR 0072).
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "log_buffer.h"

size_t copyRecentLogs(char* buffer, size_t bufferSize);
// Boot-allocated /api/logs response buffer (ring capacity * LOG_LINE_MAX + 1).
// Returns nullptr with *size = 0 until paLogRingApplyBootDepth() has run or if
// its allocation failed. Sized and synchronised for exactly one caller
// (handleLogsGet(), src/web/api_logs.cpp) - do not add a second caller from
// another task; see getLogBufferCount()/copyLogLineAt() below instead (#239).
char* recentLogsBodyBuffer(size_t* size);
uint32_t copyNewLogLinesSince(uint32_t lastSent, char out[][LOG_LINE_MAX], size_t maxLines,
                              size_t* linesCopied);
// getLogBufferCount()/copyLogLineAt(): read the log ring directly, one line
// at a time, each call independently locked (logMux, src/main.cpp) and
// released before returning - no shared buffer, no lock held across a
// multi-line read. This is what the Console's system.status.logs query is
// built on (src/console/console_module.cpp, #239) instead of borrowing
// recentLogsBodyBuffer()/copyRecentLogs() above.
size_t getLogBufferCount();
bool copyLogLineAt(size_t idx, char* out, size_t outSize);
