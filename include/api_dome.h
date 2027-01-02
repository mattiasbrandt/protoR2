// =============================================================================
// include/api_dome.h
//
// Dome layout relay endpoint and the WiFi share's press, written against the
// project-owned WebRequest seam (ADR 0021) and bound by the seam route table.
// Exposed so native tests can drive them directly through the host-test
// backend.
//
// The dome's motion and command endpoints live in api_drive.cpp, with the rest
// of the drive route group.
// =============================================================================
#pragma once

#include "dome_wifi_share.h"
#include "web_request.h"

// GET /api/dome/layout - dome layout JSON cache relay.
void handleDomeLayoutGet(WebRequest& req);

// POST /api/dome/wifi-share - the builder's press that sends the body's WiFi
// settings to the dome over the slip ring (include/dome_wifi_share.h). No
// fields. 200 {"ok":true} once DomeLinkTask has the request; 409 with the
// reason when the dome does not take a share, the link is off the slip ring,
// the body has no network of its own, or a share is being sent. The answer
// never carries a credential.
void handleDomeWifiSharePost(WebRequest& req);

// The builder's press, for the route and the Console alike: asks
// domeWifiShareRefusal() of the link as it is now and, when nothing refuses,
// sets DomeLinkTask's one-shot request. kNone once the request is set. Reads
// only flags and the share's state, never a credential. Any task; never
// blocks.
DomeWifiShareRefusal domeWifiSharePress();
