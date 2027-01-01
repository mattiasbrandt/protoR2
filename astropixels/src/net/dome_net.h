// =============================================================================
// astropixels/src/net/dome_net.h
//
// The dome's network on the device, over the pure rules in wifi_rules.h:
//
//   - the posture at boot: a saved network is joined (WiFi Client Mode, the
//     normal posture), first boot hosts AstroPixels / Astromech at
//     192.168.4.1, the 3-power-cycle gesture hosts it on its default password;
//   - the web server and ArduinoOTA start once, when the dome first has an
//     address, never directly in setup(), and survive a lost network: the
//     server listens on every address, and the Origin rule reads the address
//     the dome has now;
//   - mDNS astropixelsplus.local while a network is joined;
//   - a scan for the WiFi page, and the save that joins another network.
//
// One network task ("DomeNet") owns the radio: it runs the pure step on the
// WiFi events, starts the server, mDNS and scans, and joins after a save.
// Handlers only read its snapshot or ask it for something, so no blocking
// call runs in a handler or on the owner loop. A network fault never restarts
// the dome and never touches an output (ADR 0032).
// =============================================================================
#pragma once

#include <stddef.h>

#include "dome_result.h"
#include "wifi_rules.h"

// setup(), after domeOwnerBegin() and domeUpdateBegin(): reads apx_net, counts
// the recovery gesture, starts the network task and the posture.
void domeNetworkBegin();

// The dome's current address as dotted text, for the Origin rule; "" while it
// has none. Any task.
void domeNetworkCurrentIp(char* out, size_t outSize);

// The last snapshot, with no password in it. Any task.
void domeNetViewRead(DomeNetView* out);
// The status's wifi block: the snapshot and the signal now. Any task.
void domeNetStatusRead(DomeWifiStatus* out);
// The last scan. Any task.
void domeNetScanRead(DomeScanView* out);

// Asks the network task for a scan. Any task; never blocks.
bool domeNetScanRequest();

// The one function that saves a network and joins it: POST /api/wifi now, and
// the body's WiFi share after it. Stores the change in apx_net before it
// returns; when the mode, the network or its password changed, the network
// task joins a second later, after the answer has reached the browser. No
// restart: a restart in the first 30 s after an update would undo it
// (astropixels/src/update/dome_update.h). kOk once stored, kBusy when the
// store could not take it. A web server task, never the owner loop.
DomeResult domeNetSaveAndJoin(const DomeNetChange& change);
