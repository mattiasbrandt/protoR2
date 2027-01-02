// =============================================================================
// include/web_network_manager.h
//
// Project-owned network manager seam (#188). Handles WiFi event
// registration and boot posture application.
//
// Architecture:
//   - Vendor-free interface, no #include <WiFi.h> or vendor types in signatures
//   - One translation unit per composition, each guarded whole-file, no #else
//     inside a backend (#188 coordinator ruling 4):
//     src/web/web_network_manager_native.cpp -- Arduino/esp_wifi device backend (artoo-esp32)
//     src/web/web_network_manager_hosted.cpp -- ESP-Hosted SDIO backend (FireBeetle 2, #189)
//     src/web/web_network_manager_none.cpp   -- no network backend (ADR 0032 zero-backend)
//     src/native_test_stubs.cpp              -- host-test backend
//   - Event handling (translation, logging, server startup) is the backend's job
//   - Boot posture application is the backend's job
//   - Copy-out semantics for strings: no vendor lifetime crosses the seam
//   - Zero backends is a legal composition (ADR 0032): no at-least-one assertion
// =============================================================================
#pragma once

#include "config.h"
#include "config_store.h"
#include "wifi_boot_decision.h"

// At most one network backend may be selected (ADR 0029). A Board Variant
// declaring both PA_CAP_NATIVE_WIFI and PA_CAP_HOSTED_WIFI would compile two
// definitions of every seam function below and fail at link with a
// duplicate-symbol error that names none of this -- catching it here instead
// gives the maintainer adding a board the actual invariant, not a linker
// puzzle. Zero backends stays legal (ADR 0032, zero-backend composition):
// this is *at most* one, not *exactly* one.
static_assert(!(PA_CAP_NATIVE_WIFI && PA_CAP_HOSTED_WIFI),
              "at most one network backend capability (PA_CAP_NATIVE_WIFI, PA_CAP_HOSTED_WIFI) "
              "may be enabled per board");

// Initialize network manager: register WiFi event handler and prepare for
// bootstrap. Called once at boot from webServerInit() (web_server.cpp).
// Idempotent. If no network backend is configured, this does nothing and
// the web server is never started (ADR 0032, zero-backend legality).
void networkManagerInitialize();

// Apply WiFi boot posture: enter the requested WiFi mode (provisioning,
// client mode, standalone AP, or recovery).
// Called from webNetworkBootstrap() in web_network_bootstrap.cpp.
void networkManagerApplyBootPosture(WifiBootPosture posture, const WifiConfig& settings);

// Query current WiFi connectivity status. Reads the wireless radio state
// (mode, signal strength, connection status, network addresses) and derives
// project-owned connectivity flags for API payloads.
// Vendor-free caller semantics: no vendor types cross the seam (ADR 0021);
// each backend reads its hardware and returns a snapshot. Strings use copy-out:
// the caller supplies buffers; the backend fills them and returns the snapshot.
// Returns: connectivity flags + string copies (AP IP, STA IP, STA SSID)
// No allocation, no blocking, no global side effects.
// thread-safe: yes (each call reads volatile device state independently)
struct WifiConnectivityStatus {
    bool wifiConnected;       // true if WiFi is available (AP active OR STA connected)
    bool wifiClientConnected; // true if at least one station is attached to soft AP
    long wifiRssi;            // signal strength in dBm (0 when STA disconnected)
    bool staConnected;        // true when STA is connected to upstream AP
    bool staEnabled;          // true when STA mode is active (STA or AP+STA)
    char apIp[16];            // AP IP address (dotted-quad + NUL), "0.0.0.0" if AP not active
    char staIp[16];           // STA IP address (dotted-quad + NUL), empty if not connected
    char staSsid[WIFI_SSID_MAX_LEN + 1];  // STA network name, empty if not connected
};

WifiConnectivityStatus networkManagerQueryConnectivity();

// Quick query: is the STA connected to an upstream AP? Used on Core 1 loop
// (e.g., src/tasks/dome_link.cpp) where heap allocation and blocking calls
// are forbidden. Reads an event-cached flag (set by the backend's WiFi event
// handler) rather than querying hardware directly — no WiFi.h or vendor calls.
// thread-safe: yes (volatile bool read)
bool networkManagerStationConnected();

// The controller's own IPv4 address, packed a << 24 | b << 16 | c << 8 | d:
// its station's while it has one, else the one it hosts, else 0. Event-cached
// like networkManagerStationConnected(), so Core 1 may read it: no vendor
// call, which on an ESP-Hosted board is a call to the radio co-processor.
// DomeLinkTask sends it to the dome in #PAID.
// thread-safe: yes (volatile uint32_t reads)
uint32_t networkManagerOwnIpV4();

