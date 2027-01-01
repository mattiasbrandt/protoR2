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
        // First boot, or a layout this firmware did not write (a later image
        // Go back left behind): its settings are cleared before this layout's
        // number is written, so no boot ever reads them in this layout's
        // meanings. The recovery count is kept. A key that could not be
        // cleared leaves the old number standing, and the next boot tries again.
        bool cleared = true;
        for (size_t i = 0; i < kDomeSettingsKeyCount; i++) {
            const DomeSettingsKey& row = kDomeSettingsKeys[i];
            if (domeSettingsKeyClearedOnNewLayout(row) && prefs.isKey(row.key) && !prefs.remove(row.key)) {
                cleared = false;
            }
        }
        if (!cleared || prefs.putUChar(kApxNetKeySchema, kApxNetSchema) != 1) {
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
    DomeNetStoreStep steps[kDomeNetStoreStepsMax];
    const size_t count = domeNetStorePlan(before, after, steps, kDomeNetStoreStepsMax);
    if (count == 0) {
        return true;
    }
    Preferences prefs;
    if (!prefs.begin(kApxNetNamespace, false)) {
        return false;
    }
    // In the plan's order, stopping at the first failure: every put commits on
    // its own, and the order is what keeps a new name from standing beside the
    // old network's password.
    bool ok = true;
    for (size_t i = 0; ok && i < count; i++) {
        switch (steps[i]) {
            case DomeNetStoreStep::kRemovePassword:
                ok = writeString(prefs, kApxNetKeyPassword, "");
                break;
            case DomeNetStoreStep::kWriteSsid:
                ok = writeString(prefs, kApxNetKeySsid, after.ssid);
                break;
            case DomeNetStoreStep::kWritePassword:
                ok = writeString(prefs, kApxNetKeyPassword, after.password);
                break;
            case DomeNetStoreStep::kWriteApPassword:
                ok = writeString(prefs, kApxNetKeyApPassword, after.apPassword);
                break;
            case DomeNetStoreStep::kWriteBodyIp:
                ok = prefs.putUInt(kApxNetKeyBodyIp, after.bodyIp) == 4;
                break;
            case DomeNetStoreStep::kWriteMode:
                ok = prefs.putUChar(kApxNetKeyMode, (uint8_t)after.mode) == 1;
                break;
        }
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
