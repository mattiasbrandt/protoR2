// =============================================================================
// astropixels/src/dome_network.h
//
// The dome's network: its default access point, AstroPixels / Astromech at
// 192.168.4.1, the same default the previous dome firmware had. The HTTP
// server starts from the WiFi event callback path once the access point is
// up, never directly in setup(). A network fault never restarts the dome and
// never touches an output (ADR 0032).
// =============================================================================
#pragma once

#include <stddef.h>

// setup(): start the access point.
void domeNetworkBegin();

// The dome's current address as dotted text, for the Origin rule.
void domeNetworkCurrentIp(char* out, size_t outSize);
