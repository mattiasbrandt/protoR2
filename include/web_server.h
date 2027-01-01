// =============================================================================
// include/web_server.h
//
// =============================================================================
#pragma once

#include <Arduino.h>

#include <cstddef>
#include <cstdint>

#include "config.h"
#include "log_buffer.h"
#include "log_ring_access.h"
#include "logging.h"
#include "web_server_psychic.h"  // webLittleFsMounted()
#include "web_restart.h"  // requestSystemRestart(); SafetyMonitor carries it out (src/tasks/safety.cpp)

// Network Recovery Mode local entry gesture (ADR 0015). See
// include/wifi_recovery_gesture.h for the pure decision rule. The count is
// persisted under NVS_NAMESPACE so it survives the reboot(s) the gesture
// itself requires; it is cleared once uptime confirms the boot was not part
// of a rapid power-cycle sequence (see include/wifi_recovery_gesture.h for
// kWifiRecoveryCycleKey).
extern const uint32_t WIFI_RECOVERY_GESTURE_STABLE_MS;

// HTTP server bootstrap: start PsychicHttp, mDNS, and OTA. Called from
// handleWiFiEvent() in web_network_bootstrap.cpp when WiFi is ready.
// Must be called from the WiFi event callback path, never directly from setup().
void startHttpServerOnce();

bool buildStatusJson(char* buffer, size_t bufferSize);
void requestStatusBroadcastNow();
bool webOtaActive();
void webServerInit();
// Returns true when at least one client is connected to the SSE event stream.
bool webServerHasSSEClients();
