// =============================================================================
// astropixels/src/net/net_store.h
//
// apx_net in NVS (astropixels/src/settings/keys.h), the one store of the
// dome's network: the WiFi driver's own copy is turned off (dome_net.cpp), so
// nothing else outlives a save. An empty value is kept as an absent key.
// Blocking flash reads and writes: callers are the network task, setup() and
// the one save a route asks for, never the owner loop.
// =============================================================================
#pragma once

#include <stdint.h>

#include "wifi_rules.h"

// Reads apx_net into out. A key that is absent, or holds a value this
// firmware cannot use, reads as its default: first boot is all defaults,
// the access point. False when the namespace could not be opened; out then
// holds the defaults.
bool domeNetStoreLoad(DomeNetSettings* out);

// Writes every key whose value differs between before and after. False when
// any write failed; the caller then reads the store again, which is what the
// flash now holds.
bool domeNetStoreWrite(const DomeNetSettings& before, const DomeNetSettings& after);

// The recovery gesture's power-on count (include/wifi_recovery_gesture.h).
uint8_t domeNetStoreRecoveryCount();
bool domeNetStoreSetRecoveryCount(uint8_t count);
