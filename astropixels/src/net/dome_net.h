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
//   - mDNS astropixelsplus.local while a network is joined, and the lookups
//     by which the link finds the body there;
//   - a scan for the WiFi page, and the save that joins another network.
//
// One network task ("DomeNet") owns the radio: it runs the pure step on the
// WiFi events, starts the server, mDNS and scans, and joins after a save.
// Handlers only read its snapshot or ask it for something, so no blocking
// call runs in a handler or on the owner loop. A network fault never restarts
// the dome and never touches an output (ADR 0032).
// =============================================================================
#pragma once

#include <stdint.h>

#include <stddef.h>

#include "dome_result.h"
#include "wifi_rules.h"

// Not measured yet. On this stack: initPsychicWebServer() and the OTA task's
// start, WiFi.begin() (which stops only a connected station itself), a
// disconnectAsync() and a 50 ms wait, WiFi.softAP(), MDNS.begin(), an NVS read
// and write, a scan copy (about 420 B of locals), and the start and read of an
// mDNS lookup. The body calls
// WiFi.begin() and its NVS reads from setup() on loopTask (src/main.cpp
// webServerInit(), CONFIG_ARDUINO_LOOP_STACK_SIZE 8,192). GET
// /api/health/detail reports the free stack of every dome task, this one
// included (#640), and this figure is to be set from that reading.
constexpr uint32_t kDomeNetTaskStackBytes = 5120;

// setup(), after domeOwnerBegin() and domeUpdateBegin(): reads apx_net, counts
// the recovery gesture, starts the network task and the posture.
void domeNetworkBegin();

// The last snapshot, with no password in it. Any task.
void domeNetViewRead(DomeNetView* out);
// The status's wifi block: the snapshot and the signal now. Any task.
void domeNetStatusRead(DomeWifiStatus* out);
// The last scan. Any task.
void domeNetScanRead(DomeScanView* out);

// Asks the network task for a scan. Any task; never blocks.
bool domeNetScanRequest();

// An mDNS lookup of a host name on the joined network, for the link's UDP peer
// (astropixels/src/link/dome_link.h). The network task owns mDNS, so it runs
// the query, asynchronously: nothing waits on it, and no query outlives
// mDNS's stop. A name asked while one is running waits for it. Any task;
// never blocks.
void domeNetMdnsLookupRequest(const char* name);

struct DomeNetLookups {
    uint32_t answerIp;  // the last address found; 0 while none was
    uint32_t answers;   // lookups that found an address
    uint32_t fails;     // lookups that found none, or could not run
};

void domeNetMdnsLookupsRead(DomeNetLookups* out);

// The one function that saves a network and joins it: POST /api/wifi, and
// the body's WiFi share through domeNetShareSave(). Stores the change in
// apx_net before it returns; when the mode, the network or its password
// changed, the network task joins a second later, after the answer has reached
// the browser. No restart: a restart in the first 30 s after an update would
// undo it (astropixels/src/update/dome_update.h). kOk once stored, kBusy when
// the store could not take it. A web server task or the network task, never
// the owner loop or the link task: it waits for the store.
DomeResult domeNetSaveAndJoin(const DomeNetChange& change);

// The body's WiFi share, whole (astropixels/src/link/wifi_share.h), handed to
// the network task, which stores it through domeNetSaveAndJoin() on its next
// pass and wipes its copy. The link task; never blocks. False while an
// earlier share still waits. The caller wipes change.
bool domeNetShareSave(const DomeNetChange& change);

// How the shares the network task took ended: done counts them, stored says
// whether the last one was stored. Any task.
struct DomeNetShareResult {
    uint32_t done;
    bool stored;
};

void domeNetShareResultRead(DomeNetShareResult* out);
