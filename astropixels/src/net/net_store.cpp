// =============================================================================
// astropixels/src/net/net_store.cpp
//
// apx_net in NVS (net_store.h).
// =============================================================================

#include "net_store.h"

#include <Preferences.h>
#include <string.h>

#include "../settings/keys.h"
#include "logging.h"

static const char* TAG = "WiFi";

namespace {

// Preferences::getString() logs an error for an absent key, so it is asked
// only for a key that is there. A value longer than its field is not one this
// firmware wrote, and reads as absent.
template <size_t N>
void readString(Preferences& prefs, const char* key, char (&out)[N]) {
    out[0] = '\0';
    if (!prefs.isKey(key) || prefs.getString(key, out, N) == 0) {
        out[0] = '\0';
    }
}

// An empty value is an absent key.
bool writeString(Preferences& prefs, const char* key, const char* value) {
    if (value[0] == '\0') {
        return !prefs.isKey(key) || prefs.remove(key);
    }
    return prefs.putString(key, value) == strlen(value);
}

}  // namespace

bool domeNetStoreLoad(DomeNetSettings* out) {
    *out = {};
    out->mode = DomeWifiMode::kAccessPoint;
    Preferences prefs;
    if (!prefs.begin(kApxNetNamespace, false)) {
        PA_LOG_ERROR(TAG, "the network settings could not be read; hosting AstroPixels");
        return false;
    }
    if (prefs.getUChar(kApxNetKeySchema, 0) != kApxNetSchema) {
        // First boot, or a layout this firmware did not write: nothing in it
        // is read, and the schema is written now for the keys a save adds.
        if (prefs.putUChar(kApxNetKeySchema, kApxNetSchema) != 1) {
            PA_LOG_WARN(TAG, "the network settings layout could not be written");
        }
        prefs.end();
        return true;
    }
    const uint8_t mode = prefs.getUChar(kApxNetKeyMode, (uint8_t)DomeWifiMode::kAccessPoint);
    out->mode = mode == (uint8_t)DomeWifiMode::kStation ? DomeWifiMode::kStation : DomeWifiMode::kAccessPoint;
    readString(prefs, kApxNetKeySsid, out->ssid);
    readString(prefs, kApxNetKeyPassword, out->password);
    readString(prefs, kApxNetKeyApPassword, out->apPassword);
    if (strlen(out->apPassword) < kDomeApPasswordMin) {
        out->apPassword[0] = '\0';
    }
    out->bodyIp = prefs.getUInt(kApxNetKeyBodyIp, 0);
    prefs.end();
    return true;
}

bool domeNetStoreWrite(const DomeNetSettings& before, const DomeNetSettings& after) {
    Preferences prefs;
    if (!prefs.begin(kApxNetNamespace, false)) {
        return false;
    }
    bool ok = true;
    if (after.mode != before.mode) {
        ok = prefs.putUChar(kApxNetKeyMode, (uint8_t)after.mode) == 1 && ok;
    }
    if (strcmp(after.ssid, before.ssid) != 0) {
        ok = writeString(prefs, kApxNetKeySsid, after.ssid) && ok;
    }
    if (strcmp(after.password, before.password) != 0) {
        ok = writeString(prefs, kApxNetKeyPassword, after.password) && ok;
    }
    if (strcmp(after.apPassword, before.apPassword) != 0) {
        ok = writeString(prefs, kApxNetKeyApPassword, after.apPassword) && ok;
    }
    if (after.bodyIp != before.bodyIp) {
        ok = prefs.putUInt(kApxNetKeyBodyIp, after.bodyIp) == 4 && ok;
    }
    prefs.end();
    return ok;
}

uint8_t domeNetStoreRecoveryCount() {
    Preferences prefs;
    if (!prefs.begin(kApxNetNamespace, false)) {
        return 0;
    }
    const uint8_t count = prefs.getUChar(kApxNetKeyRecoveryCount, 0);
    prefs.end();
    return count;
}

bool domeNetStoreSetRecoveryCount(uint8_t count) {
    Preferences prefs;
    if (!prefs.begin(kApxNetNamespace, false)) {
        return false;
    }
    const bool ok = prefs.putUChar(kApxNetKeyRecoveryCount, count) == 1;
    prefs.end();
    return ok;
}
