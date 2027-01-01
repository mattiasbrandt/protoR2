// =============================================================================
// astropixels/src/net/wifi_rules.h
//
// The dome's WiFi rules, pure: no Arduino, no ESP-IDF, built in env:native.
// The network task (dome_net.h) reads the radio and the store, hands the
// values in, and carries out what comes back.
//
// Postures, in the shape of the body's include/wifi_boot_decision.h (ADR 0015),
// which the dome cannot include as it is (it pulls in the body's config):
//
//   station       WiFi Client Mode, the normal posture: every start once a
//                 network is saved. No AstroPixels network beside it.
//   access point  the dome's own network, AstroPixels at 192.168.4.1: first
//                 boot, or the builder's choice, on the saved apPassword.
//   recovery      the 3-power-cycle gesture (include/wifi_recovery_gesture.h):
//                 the access point on its default password, so a builder who
//                 no longer knows the one they set can still reach the page.
//
// Station trouble never falls back to the access point (ADR 0015): it sets
// lastError, which the status and the heartbeat carry, and the dome keeps
// trying. A network fault never restarts the dome (ADR 0032), and is never a
// start-up fault of the update proof: only a web server that was asked to
// start and could not is one (update_rules.h domeWebStartFault()).
//
// Addresses are IPv4 in host order, a.b.c.d packed as a << 24 | ... | d; 0 is
// none.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

constexpr uint32_t domeIpPack(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return (uint32_t)a << 24 | (uint32_t)b << 16 | (uint32_t)c << 8 | (uint32_t)d;
}

// Enough for a dotted IPv4 address and its terminator.
constexpr size_t kDomeIpTextMax = 16;

// Writes ip as dotted text, "" for 0.
void domeIpFormat(uint32_t ip, char* out, size_t outSize);
// Reads exactly four dotted numbers of 0 to 255. False for anything else,
// 0.0.0.0 included.
bool domeIpParse(const char* text, uint32_t* out);

// The previous dome firmware's defaults, kept: the same network a builder's
// phone already knows.
constexpr char kDomeApSsid[] = "AstroPixels";
constexpr char kDomeApDefaultPassword[] = "Astromech";
constexpr uint32_t kDomeApIp = domeIpPack(192, 168, 4, 1);
// mDNS, in station mode: astropixelsplus.local.
constexpr char kDomeMdnsName[] = "astropixelsplus";

// Byte lengths the ESP-IDF station and access point configs hold.
constexpr size_t kDomeSsidMax = 32;
constexpr size_t kDomePasswordMax = 63;
// The WPA2 passphrase, for the dome's own network.
constexpr size_t kDomeApPasswordMin = 8;

// A join with no address this long after the network took it is no_address.
constexpr uint32_t kDomeWifiAddressWaitMs = 15000;
// A station with no address and no event for this long has stopped trying
// (the framework gives up on some reasons), and is asked to join again.
constexpr uint32_t kDomeWifiRetryQuietMs = 30000;
// A radio set that did not take - WiFi.begin() refused while a join or a scan
// was still running, or the access point did not start - is asked again this
// much later, with the settings as they are then, for as long as it takes.
constexpr uint32_t kDomeWifiJoinAgainMs = 1000;
// For this long after a join begins, a failure is dropped, not reported: the
// join it stopped can still deliver its last events, and on the same network
// their name cannot tell them apart. The new join posts its own failures:
// each try scans and authenticates for longer than this.
constexpr uint32_t kDomeWifiJoinSettleMs = 1000;
// This many radio sets refused in a row are a lastError of their own,
// not_started, so a builder sees why a station never joins. The dome keeps
// asking every kDomeWifiJoinAgainMs.
constexpr uint8_t kDomeWifiRefusalsReported = 3;

// The ESP-IDF disconnect reasons this file names (wifi_err_reason_t,
// esp_wifi_types_generic.h in the pinned framework). dome_net.cpp checks each
// against the framework's own constant at compile time.
constexpr uint8_t kDomeWifiReasonAssocLeave = 8;  // the dome's own disconnect()
constexpr uint8_t kDomeWifiReason4WayHandshakeTimeout = 15;
constexpr uint8_t kDomeWifiReason8021xAuthFailed = 23;
constexpr uint8_t kDomeWifiReasonNoApFound = 201;
constexpr uint8_t kDomeWifiReasonAuthFail = 202;
constexpr uint8_t kDomeWifiReasonHandshakeTimeout = 204;
constexpr uint8_t kDomeWifiReasonConnectionFail = 205;
constexpr uint8_t kDomeWifiReasonNoApFoundCompatibleSecurity = 210;
constexpr uint8_t kDomeWifiReasonNoApFoundAuthmodeThreshold = 211;
constexpr uint8_t kDomeWifiReasonNoApFoundRssiThreshold = 212;

enum class DomeWifiMode : uint8_t { kAccessPoint, kStation };
enum class DomeWifiPosture : uint8_t { kAccessPoint, kStation, kRecovery };

// GET /api/wifi `mode`: station or ap. Status wifi.mode: station, ap or recovery.
const char* domeWifiModeWord(DomeWifiMode mode);
const char* domeWifiPostureWord(DomeWifiPosture posture);

// What apx_net holds (astropixels/src/settings/keys.h).
struct DomeNetSettings {
    DomeWifiMode mode;
    char ssid[kDomeSsidMax + 1];
    char password[kDomePasswordMax + 1];
    char apPassword[kDomePasswordMax + 1];  // "" is the default
    uint32_t bodyIp;                        // the manual body address; 0 is none
};

// recovery, then a saved network (station mode with a name), then the access
// point.
DomeWifiPosture domeWifiDecidePosture(const DomeNetSettings& settings, bool recoveryRequested);

bool domeWifiApPasswordIsDefault(const DomeNetSettings& settings);

// What the radio is set to for a posture. The strings point into settings or
// at the constants above.
struct DomeWifiRadioPlan {
    bool station;
    const char* ssid;
    const char* password;
    bool accessPoint;
    const char* apSsid;
    const char* apPassword;
};

DomeWifiRadioPlan domeWifiRadioPlan(const DomeNetSettings& settings, DomeWifiPosture posture);

// lastError.
enum class DomeWifiError : uint8_t { kNone, kWrongPassword, kNotFound, kNoAddress, kNotStarted, kOther };

// Authentication failures and the handshake timeouts are wrong_password, the
// four no-AP reasons not_found; any other is kOther, shown by its number.
DomeWifiError domeWifiErrorFromReason(uint8_t reason);

// "none", "wrong_password", "not_found", "no_address", or the reason's number.
constexpr size_t kDomeWifiErrorTextMax = 16;
void domeWifiErrorText(DomeWifiError error, uint8_t reason, char* out, size_t outSize);

// --- The network step --------------------------------------------------------

enum class DomeNetEventKind : uint8_t {
    kApStarted,         // ip: the access point's address
    kStaStarted,
    kStaConnected,      // the network took the join; no address yet
    kStaGotIp,          // ip: the address
    kStaLostIp,
    kStaDisconnected,   // reason: wifi_err_reason_t
};

struct DomeNetEvent {
    DomeNetEventKind kind;
    uint32_t ip;
    uint8_t reason;
    // The network a kStaConnected or kStaDisconnected names; "" for the rest.
    char ssid[kDomeSsidMax + 1];
};

struct DomeNetState {
    DomeWifiPosture posture;
    uint32_t ip;               // the dome's address now; 0 while it has none
    DomeWifiError lastError;
    uint8_t lastReason;        // for kOther
    bool serverAsked;          // the web server was asked to start: once, ever
    bool mdnsRunning;
    bool joined;               // the network took the join, and no address came yet
    uint32_t joinedAtMs;
    uint32_t lastStaEventMs;   // the last station event, or the last join asked
    bool everHadAddress;
    uint32_t reconnects;       // the station got its address back after losing it
    uint32_t changes;          // every change above the event stream shows

    // The join the radio was last set for. Station events naming another
    // network are an earlier join's, and are ignored.
    char joinSsid[kDomeSsidMax + 1];
    bool settling;             // inside kDomeWifiJoinSettleMs of the join
    uint32_t settleUntilMs;
    uint8_t refusals;          // radio sets refused in a row
    bool joinAgainArmed;       // the radio set did not take; ask again at joinAgainAtMs
    uint32_t joinAgainAtMs;
};

struct DomeNetActions {
    bool startServer;  // the web server and ArduinoOTA; once
    bool startMdns;
    bool stopMdns;
    // Set the radio for the posture again, from the settings as they are now:
    // a set that did not take, or a station that stopped trying.
    bool joinAgain;
};

// A posture starts: at boot, and again when the builder saves another one.
// The server, once asked, stays asked: nothing restarts. From one hosting
// posture to another the address stays: the access point keeps 192.168.4.1,
// and the framework posts no new start for a config it already runs.
DomeNetActions domeNetBegin(DomeNetState& state, DomeWifiPosture posture, uint32_t nowMs);

// The radio was set for the posture: ok when WiFi.begin() started the join, or
// the access point came up; ssid the network a station joins. Not ok is asked
// again kDomeWifiJoinAgainMs later (joinAgain), without an end. A station join
// that started opens the settling time, and names the join.
void domeNetRadioSet(DomeNetState& state, bool ok, const char* ssid, uint32_t nowMs);

// A radio event. Station events in the access point postures are ignored: a
// scan turns the station interface on beside the access point.
DomeNetActions domeNetOnEvent(DomeNetState& state, const DomeNetEvent& event, uint32_t nowMs);

// The timers: the end of settling, no_address after a join, asking again
// after a set that did not take, and asking a quiet station to join again.
DomeNetActions domeNetTick(DomeNetState& state, uint32_t nowMs);


// The address the Origin rule reads as the dome's own.
uint32_t domeNetCurrentIp(const DomeNetState& state);

// --- What routes and the status read -----------------------------------------

// Settings and state with no password in it: the one thing a route reads.
struct DomeNetView {
    DomeWifiMode mode;
    char ssid[kDomeSsidMax + 1];
    bool staPasswordSet;
    bool apPasswordSet;         // a password of the builder's own is saved
    bool apPasswordIsDefault;   // the dome's own network still has Astromech
    uint32_t bodyIp;
    DomeWifiPosture posture;
    uint32_t ip;
    DomeWifiError lastError;
    uint8_t lastReason;
    uint32_t reconnects;
    uint32_t changes;
};

// The saved part alone: what a save changes.
DomeNetView domeNetSavedViewOf(const DomeNetSettings& settings);
// saved, with the state's part filled in.
DomeNetView domeNetViewWithState(const DomeNetView& saved, const DomeNetState& state);
DomeNetView domeNetViewOf(const DomeNetSettings& settings, const DomeNetState& state);

// The status document's wifi block and the flat keys, with the body's
// meanings (src/web/api_status_serializers.cpp deriveWiFiConnectivityFields()):
// wifiConnected while hosting or joined, wifiClientConnected while a device is
// on the dome's own network, wifiRssi the station's signal or 0.
struct DomeWifiStatus {
    DomeWifiPosture posture;
    char ssid[kDomeSsidMax + 1];  // the network joined, or the one hosted
    uint32_t ip;
    int8_t rssi;
    DomeWifiError lastError;
    uint8_t lastReason;
    bool apPasswordIsDefault;
    uint32_t reconnects;
    bool wifiConnected;
    bool wifiClientConnected;
};

// rssi: the station's reading now; apStations: devices on the dome's network.
DomeWifiStatus domeWifiStatusOf(const DomeNetView& view, int8_t rssi, unsigned apStations);

// GET /api/wifi.
constexpr size_t kDomeWifiJsonMax = 512;
bool domeWifiFormat(char* out, size_t outSize, const DomeNetView& view);

// --- POST /api/wifi ----------------------------------------------------------

enum class DomeNetModeChange : uint8_t { kKeep, kStation, kAccessPoint };

// What a save changes. A field not given keeps what is stored.
struct DomeNetChange {
    DomeNetModeChange mode;
    bool ssidGiven;
    char ssid[kDomeSsidMax + 1];
    bool passwordGiven;
    char password[kDomePasswordMax + 1];
    bool apPasswordGiven;
    char apPassword[kDomePasswordMax + 1];
    bool bodyIpGiven;
    uint32_t bodyIp;
};

// The form as the route read it: null for a field the request did not carry.
// Each value may be one byte longer than the longest valid one, so an overlong
// value is seen as overlong rather than as a valid cut one.
struct DomeNetForm {
    const char* mode;
    const char* ssid;
    const char* password;
    const char* apPassword;
    const char* bodyIp;
};

// True when the form is a change the dome can use, written to out. Empty
// fields keep what is stored, except bodyIp, where empty clears it (ADR 0015:
// an omitted password keeps the saved one). mode is station or ap; ssid at most
// 32 bytes; a password at most 63; an apPassword 8 to 63; bodyIp dotted IPv4.
// A form that changes nothing is not one.
bool domeNetChangeParse(const DomeNetForm& form, DomeNetChange* out);

// Clears a buffer that held a password, in a way the compiler keeps.
void domeWipe(void* buffer, size_t size);

// Applies change to settings. True when the network part changed - the mode,
// the name or the password - so the dome must join again. A new name with no
// password given is an open network, never the old network's password.
bool domeNetChangeApply(DomeNetSettings& settings, const DomeNetChange& change);

// Whether a save sets the radio again: when the mode, the network or its
// password changed, and when the posture the saved settings decide differs
// from the live one. In recovery, only a save that names the network (a
// mode, a name or a password) leaves it: a builder who sets only the body
// address or the own network's password stays on the page they are on.
bool domeNetSaveJoins(const DomeNetChange& change, bool networkChanged, DomeWifiPosture decided,
                      DomeWifiPosture live);

// --- GET /api/wifi/scan -------------------------------------------------------

constexpr size_t kDomeScanMax = 12;
// A result younger than this is answered as it is; an older one asks for a
// fresh scan.
constexpr uint32_t kDomeScanFreshMs = 10000;
constexpr size_t kDomeScanJsonMax = 1024;

struct DomeScanNetwork {
    char ssid[kDomeSsidMax + 1];
    int8_t rssi;
};

struct DomeScanView {
    bool scanning;   // a scan is asked for or running
    bool have;       // a scan finished at least once
    uint32_t takenAtMs;
    // The last scan failed (the radio was busy joining); the list, if any, is
    // the one before. A failure younger than kDomeScanFreshMs is not retried.
    bool failed;
    uint32_t failedAtMs;
    uint8_t count;
    DomeScanNetwork networks[kDomeScanMax];  // strongest first, one per name
};

// Adds a network: a hidden one (no name) is skipped, a name already listed
// keeps its stronger signal, and a full list drops the weakest.
void domeScanAdd(DomeScanView& view, const char* ssid, int8_t rssi);

// {"scanning":true} while a scan runs; otherwise the list and its age, and
// "failed":true after a failed scan. The list is cut where the next name would
// not fit, never the document.
bool domeScanFormat(char* out, size_t outSize, const DomeScanView& view, uint32_t nowMs);

// Whether the scan route asks for a scan now: none is running, and neither a
// list nor a failure is younger than kDomeScanFreshMs.
bool domeScanWanted(const DomeScanView& view, uint32_t nowMs);

// --- Writing apx_net ----------------------------------------------------------

// One write of a save, in the order the store makes them. Each commits on its
// own, so the order is what a failed write or a power cut leaves behind.
enum class DomeNetStoreStep : uint8_t {
    kRemovePassword,
    kWriteSsid,
    kWritePassword,  // after's password; an empty one removes the key
    kWriteApPassword,
    kWriteBodyIp,
    kWriteMode,
};

constexpr size_t kDomeNetStoreStepsMax = 6;

// The writes that take the store from before to after. A new name never
// stands beside the old network's password: that password is removed first,
// and the new one is written after the name. Returns the count written to out.
size_t domeNetStorePlan(const DomeNetSettings& before, const DomeNetSettings& after, DomeNetStoreStep* out,
                        size_t outMax);
