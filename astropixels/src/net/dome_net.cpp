// =============================================================================
// astropixels/src/net/dome_net.cpp
//
// The dome's network on the device (dome_net.h).
// =============================================================================

#include "dome_net.h"

#include <Arduino.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <mdns.h>
#include <sdkconfig.h>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <stdio.h>
#include <string.h>

#include "../owner_loop.h"
#include "../update/dome_ota.h"
#include "../update/dome_update.h"
#include "logging.h"
#include "net_store.h"
#include "web_server_psychic.h"
#include "wifi_recovery_gesture.h"

static const char* TAG = "WiFi";

// wifi_rules.h names the reasons by number, so it builds without ESP-IDF.
static_assert(kDomeWifiReasonAssocLeave == WIFI_REASON_ASSOC_LEAVE, "reason number");
static_assert(kDomeWifiReason4WayHandshakeTimeout == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT, "reason number");
static_assert(kDomeWifiReason8021xAuthFailed == WIFI_REASON_802_1X_AUTH_FAILED, "reason number");
static_assert(kDomeWifiReasonNoApFound == WIFI_REASON_NO_AP_FOUND, "reason number");
static_assert(kDomeWifiReasonAuthFail == WIFI_REASON_AUTH_FAIL, "reason number");
static_assert(kDomeWifiReasonHandshakeTimeout == WIFI_REASON_HANDSHAKE_TIMEOUT, "reason number");
static_assert(kDomeWifiReasonConnectionFail == WIFI_REASON_CONNECTION_FAIL, "reason number");
static_assert(kDomeWifiReasonNoApFoundCompatibleSecurity == WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY,
              "reason number");
static_assert(kDomeWifiReasonNoApFoundAuthmodeThreshold == WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD,
              "reason number");
static_assert(kDomeWifiReasonNoApFoundRssiThreshold == WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD,
              "reason number");

namespace {

void joinAgain(uint32_t nowMs);

// Not measured yet. On this stack: initPsychicWebServer() and the OTA task's
// start, WiFi.begin() (which stops only a connected station itself), a
// disconnectAsync() and a 50 ms wait, WiFi.softAP(), MDNS.begin(), an NVS read
// and write, a scan copy (about 420 B of locals), and the start and read of an
// mDNS lookup. The body calls
// WiFi.begin() and its NVS reads from setup() on loopTask (src/main.cpp
// webServerInit(), CONFIG_ARDUINO_LOOP_STACK_SIZE 8,192). The dome's health
// slice (#640, 1d1) will report the free stack of every dome task, this one
// included, and this figure is to be set from that reading.
constexpr uint32_t kDomeNetTaskStackBytes = 5120;
constexpr uint32_t kDomeNetTickMs = 50;
// A save is answered before the radio changes, so the page learns it worked
// while it can still hear the dome.
constexpr uint32_t kDomeNetJoinDelayMs = 1000;
// Between stopping a running join and the next begin(): the driver's own
// disconnect is asynchronous.
constexpr uint32_t kDomeNetStopSettleMs = 50;
// The body's WIFI_RECOVERY_GESTURE_STABLE_MS (src/web/web_server.cpp): a boot
// that ran this long was not part of a rapid power-cycle gesture.
constexpr uint32_t kDomeRecoveryStableMs = 20000;
// A save waits this long for the store before it answers busy.
constexpr uint32_t kDomeStoreWaitMs = 200;
// An mDNS lookup listens this long for an answer.
constexpr uint32_t kDomeMdnsLookupMs = 1000;
// mDNS ends a search only on its own timer, once the timeout has passed since
// the search started (mdns_querier.c mdns_priv_query_start_stop()), so a
// search lives up to one timer period past its timeout, and the stop may come
// in the pass just after the start. mDNS stopping waits this long, a period
// more than that, for a running search to end.
constexpr uint32_t kDomeMdnsLookupLongestMs = kDomeMdnsLookupMs + 2u * CONFIG_MDNS_TIMER_PERIOD_MS;
constexpr size_t kDomeMdnsLookupNameMax = 15;

// WiFi events reach the task through this queue: a few a second at most, while
// the station retries, against a drain every 50 ms.
constexpr UBaseType_t kDomeNetEventQueueDepth = 16;
StaticQueue_t s_eventQueueStorage;
uint8_t s_eventQueueBuffer[kDomeNetEventQueueDepth * sizeof(DomeNetEvent)];
QueueHandle_t s_events = nullptr;
std::atomic<uint32_t> s_eventsDropped{0};

// The stored settings, passwords included, under this mutex. A save on a web
// server task and the join on the network task read them; nothing else.
StaticSemaphore_t s_storeMutexStorage;
SemaphoreHandle_t s_storeMutex = nullptr;
DomeNetSettings s_settings = {};

// What the network task publishes: the saved part, the state, the last scan,
// and the requests to it. Short copies under one spinlock.
portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
DomeNetView s_savedView = {};
uint32_t s_savedRevision = 0;
DomeNetState s_publishedState = {};
DomeScanView s_scan = {};
bool s_joinRequested = false;
uint32_t s_joinAtMs = 0;
bool s_lookupAsked = false;
char s_lookupName[kDomeMdnsLookupNameMax + 1] = {};
DomeNetLookups s_lookups = {};
// The body's WiFi share, waiting for the network task, and how the last ended.
bool s_sharePending = false;
DomeNetChange s_share = {};
DomeNetShareResult s_shareResult = {};

// Owned by the network task.
DomeNetState s_state = {};
bool s_scanRunning = false;
bool s_recoveryCleared = false;
uint32_t s_dropsWarned = 0;
mdns_search_once_t* s_search = nullptr;

uint32_t ipOf(const IPAddress& address) {
    return domeIpPack(address[0], address[1], address[2], address[3]);
}

// The network an event names, as text: the join it belongs to.
void copySsid(char (&out)[kDomeSsidMax + 1], const uint8_t* ssid, uint8_t len) {
    const size_t n = len < kDomeSsidMax ? len : kDomeSsidMax;
    memcpy(out, ssid, n);
    out[n] = '\0';
}

// The Arduino WiFi event task. Posts and returns: the network task acts.
void handleWiFiEvent(arduino_event_id_t event, arduino_event_info_t info) {
    DomeNetEvent e = {};
    switch (event) {
        case ARDUINO_EVENT_WIFI_AP_START:
            e.kind = DomeNetEventKind::kApStarted;
            e.ip = ipOf(WiFi.softAPIP());
            break;
        case ARDUINO_EVENT_WIFI_STA_START:
            e.kind = DomeNetEventKind::kStaStarted;
            break;
        case ARDUINO_EVENT_WIFI_STA_CONNECTED:
            e.kind = DomeNetEventKind::kStaConnected;
            copySsid(e.ssid, info.wifi_sta_connected.ssid, info.wifi_sta_connected.ssid_len);
            break;
        case ARDUINO_EVENT_WIFI_STA_GOT_IP:
            e.kind = DomeNetEventKind::kStaGotIp;
            e.ip = ipOf(IPAddress(info.got_ip.ip_info.ip.addr));
            break;
        case ARDUINO_EVENT_WIFI_STA_LOST_IP:
            e.kind = DomeNetEventKind::kStaLostIp;
            break;
        case ARDUINO_EVENT_WIFI_STA_DISCONNECTED:
            e.kind = DomeNetEventKind::kStaDisconnected;
            e.reason = info.wifi_sta_disconnected.reason;
            copySsid(e.ssid, info.wifi_sta_disconnected.ssid, info.wifi_sta_disconnected.ssid_len);
            break;
        default:
            return;
    }
    if (s_events == nullptr || xQueueSend(s_events, &e, 0) != pdTRUE) {
        s_eventsDropped.fetch_add(1, std::memory_order_relaxed);
    }
}

void publishSaved(const DomeNetSettings& settings) {
    const DomeNetView saved = domeNetSavedViewOf(settings);
    taskENTER_CRITICAL(&s_mux);
    s_savedView = saved;
    s_savedRevision++;
    taskEXIT_CRITICAL(&s_mux);
}

void publishState() {
    taskENTER_CRITICAL(&s_mux);
    s_publishedState = s_state;
    taskEXIT_CRITICAL(&s_mux);
}

// Sets the radio to a posture's plan. True when the join started, or the
// access point is up; false is asked again (domeNetRadioSet()). The network
// task, and setup() once.
bool applyRadio(const DomeWifiRadioPlan& plan) {
    if (plan.station) {
        // A join still running - failing and retried by the framework's own
        // event handler, which reconnects with the driver's config - makes
        // esp_wifi_set_config() in WiFi.begin() refuse (ESP_ERR_WIFI_STATE,
        // esp_wifi.h), and a connected one is only left by begin() itself
        // (STA.cpp STAClass::connect()). So it is stopped first, without a
        // wait; a begin() that still meets a join or a scan is asked again.
        if ((WiFi.getMode() & WIFI_MODE_STA) != 0) {
            WiFi.disconnectAsync(/*wifioff=*/false, /*eraseap=*/false);
            vTaskDelay(pdMS_TO_TICKS(kDomeNetStopSettleMs));
        }
        // Kept fully awake, as the previous dome firmware did: modem sleep
        // delays every line and page by up to a beacon interval, and the dome
        // is powered from the droid. Applied at the station's start.
        WiFi.setSleep(false);
        if (WiFi.getMode() != WIFI_STA) {
            WiFi.mode(WIFI_STA);
        }
        return WiFi.begin(plan.ssid, plan.password) != WL_CONNECT_FAILED;
    }
    // WiFi.mode() starts the access point on the config the driver loaded at
    // its start, and softAP() sets AstroPixels and its passphrase a few ms
    // later. The framework sets no AP config before the start: mode()
    // initialises the driver, sets the mode and calls esp_wifi_start() in one
    // call (WiFiGeneric.cpp WiFiGenericClass::mode()), and wifiLowLevelInit(),
    // the step that would have to come first, is in no public header.
    // So the AP config alone is kept in the driver's flash: from the second
    // start on, that first moment beacons AstroPixels, never a new chip's
    // open ESP_XXXXXX. The station's config stays out of flash (persistent
    // false): inside this window softAP() writes only WIFI_IF_AP
    // (AP.cpp APClass::create(), esp_wifi_set_config(WIFI_IF_AP) when the
    // config differs), and the station's is set only by WiFi.begin() on this
    // task, never between these two calls. The driver itself is a binary;
    // esp_wifi.h documents the storage as applying to the configuration set.
    WiFi.mode(WIFI_AP);
    const bool toFlash = esp_wifi_set_storage(WIFI_STORAGE_FLASH) == ESP_OK;
    const bool started = WiFi.softAP(plan.apSsid, plan.apPassword);
    if (toFlash && esp_wifi_set_storage(WIFI_STORAGE_RAM) != ESP_OK) {
        PA_LOG_ERROR(TAG, "the WiFi settings store could not be set back to memory");
    }
    if (!started) {
        return false;
    }
    return true;
}

void startServer() {
    // ArduinoOTA starts beside the server, as on the body, whatever the
    // server's own start came to.
    domeOtaBegin();
    const bool started = initPsychicWebServer();
    if (started) {
        domeOwnerReportWebListening();
    } else {
        PA_LOG_ERROR(TAG, "the web server did not start");
    }
    // Asked to start once the dome had an address: a server that could not
    // start is a start-up fault and a new image is not kept. A dome still
    // waiting for its network has asked nothing, and reports nothing.
    domeUpdateReportStartFault(domeWebStartFault(/*askedToStart=*/true, started));
}

// Ends the running lookup once it has finished, waiting at most waitMs, and
// publishes what it found. The network task.
void lookupFinish(uint32_t waitMs) {
    mdns_result_t* results = nullptr;
    if (!mdns_query_async_get_results(s_search, waitMs, &results, nullptr)) {
        return;
    }
    uint32_t ip = 0;
    for (const mdns_result_t* r = results; r != nullptr && ip == 0; r = r->next) {
        for (const mdns_ip_addr_t* a = r->addr; a != nullptr && ip == 0; a = a->next) {
            if (a->addr.type == ESP_IPADDR_TYPE_V4) {
                ip = ipOf(IPAddress(a->addr.u_addr.ip4.addr));
            }
        }
    }
    if (results != nullptr) {
        mdns_query_results_free(results);
    }
    mdns_query_async_delete(s_search);
    s_search = nullptr;
    taskENTER_CRITICAL(&s_mux);
    if (ip != 0) {
        s_lookups.answerIp = ip;
        s_lookups.answers++;
    } else {
        s_lookups.fails++;
    }
    taskEXIT_CRITICAL(&s_mux);
}

void lookupFailed() {
    taskENTER_CRITICAL(&s_mux);
    s_lookups.fails++;
    taskEXIT_CRITICAL(&s_mux);
}

// A lookup asked for starts while mDNS runs, and a running one is read without
// a wait.
void lookupPass() {
    if (s_search != nullptr) {
        lookupFinish(0);
        return;
    }
    char name[kDomeMdnsLookupNameMax + 1];
    taskENTER_CRITICAL(&s_mux);
    const bool asked = s_lookupAsked;
    s_lookupAsked = false;
    memcpy(name, s_lookupName, sizeof(name));
    taskEXIT_CRITICAL(&s_mux);
    if (!asked) {
        return;
    }
    if (!s_state.mdnsRunning) {
        lookupFailed();
        return;
    }
    s_search = mdns_query_async_new(name, nullptr, nullptr, MDNS_TYPE_A, kDomeMdnsLookupMs, 1, nullptr);
    if (s_search == nullptr) {
        lookupFailed();
    }
}

void act(const DomeNetActions& a) {
    if (a.stopMdns) {
        // MDNS.end() frees what mDNS holds, and a search can only be deleted
        // once it has finished (mdns.h mdns_query_async_delete()): a running
        // one is waited out first, which its longest life bounds.
        if (s_search != nullptr) {
            lookupFinish(kDomeMdnsLookupLongestMs);
        }
        if (s_search != nullptr) {
            // Past its longest life and still not finished, which mDNS's own
            // timer rules out: a hang. It is left to mDNS's stop rather than
            // read after it.
            PA_LOG_ERROR(TAG, "an mDNS lookup did not end before mDNS stopped");
            s_search = nullptr;
            lookupFailed();
        }
        MDNS.end();
    }
    if (a.startServer) {
        startServer();
    }
    if (a.startMdns) {
        if (MDNS.begin(kDomeMdnsName)) {
            PA_LOG_INFO(TAG, "mDNS %s.local", kDomeMdnsName);
        } else {
            PA_LOG_WARN(TAG, "mDNS did not start; reach the dome by its address");
        }
    }
    if (a.joinAgain) {
        joinAgain(millis());
    }
}

// The saved settings as they are now, into out, which the caller wipes.
bool readSettings(DomeNetSettings* out) {
    if (xSemaphoreTake(s_storeMutex, pdMS_TO_TICKS(kDomeStoreWaitMs)) != pdTRUE) {
        return false;
    }
    *out = s_settings;
    xSemaphoreGive(s_storeMutex);
    return true;
}

// A set the radio keeps refusing is asked again every second: its first
// refusal is logged, then only a refusal of another network, and the set that
// finally takes. Never a line a second.
bool s_refusalLogged = false;
char s_refusedName[kDomeSsidMax + 1] = {};

void logRadioSet(const char* name, bool ok) {
    if (!ok) {
        if (!s_refusalLogged || strncmp(name, s_refusedName, kDomeSsidMax) != 0) {
            PA_LOG_WARN(TAG, "%s did not start; asking again every second", name);
            s_refusalLogged = true;
            snprintf(s_refusedName, sizeof(s_refusedName), "%s", name);
        }
        return;
    }
    if (s_refusalLogged) {
        PA_LOG_WARN(TAG, "%s started after being refused", name);
        s_refusalLogged = false;
    } else {
        PA_LOG_INFO(TAG, "%s started", name);
    }
}

// Sets the radio for posture from the saved settings as they are now, and
// tells the step whether it took. A hosting posture that came up posts its own
// start: the framework posts no AP_START for a config it already runs
// (AP.cpp APClass::create()).
void setRadio(DomeWifiPosture posture, const DomeNetSettings& settings, uint32_t nowMs) {
    const DomeWifiRadioPlan plan = domeWifiRadioPlan(settings, posture);
    const bool ok = applyRadio(plan);
    logRadioSet(plan.station ? plan.ssid : plan.apSsid, ok);
    domeNetRadioSet(s_state, ok, plan.station ? plan.ssid : "", nowMs);
    if (ok && plan.accessPoint) {
        // Through the queue, as the event would have come: the server starts
        // on the network task, never from setup().
        DomeNetEvent started = {};
        started.kind = DomeNetEventKind::kApStarted;
        started.ip = ipOf(WiFi.softAPIP());
        if (xQueueSend(s_events, &started, 0) != pdTRUE) {
            s_eventsDropped.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

// A save's join: the posture the saved settings decide.
void joinSaved(uint32_t nowMs) {
    DomeNetSettings settings;
    if (!readSettings(&settings)) {
        // A save holds the store. Ask again on the next pass: that save need
        // not change the network, and so need not ask for a join of its own.
        taskENTER_CRITICAL(&s_mux);
        s_joinRequested = true;
        s_joinAtMs = nowMs + kDomeNetTickMs;
        taskEXIT_CRITICAL(&s_mux);
        return;
    }
    const DomeWifiPosture posture = domeWifiDecidePosture(settings, false);
    act(domeNetBegin(s_state, posture, nowMs));
    setRadio(posture, settings, nowMs);
    domeWipe(&settings, sizeof(settings));
}

// The step's joinAgain: the live posture again, recovery included, from the
// settings as they are now. lastError stays until the new join says otherwise.
void joinAgain(uint32_t nowMs) {
    DomeNetSettings settings;
    if (!readSettings(&settings)) {
        domeNetRadioSet(s_state, false, "", nowMs);
        return;
    }
    setRadio(s_state.posture, settings, nowMs);
    domeWipe(&settings, sizeof(settings));
}

void scanPass(uint32_t nowMs) {
    bool wanted;
    taskENTER_CRITICAL(&s_mux);
    wanted = s_scan.scanning;
    taskEXIT_CRITICAL(&s_mux);
    if (!wanted) {
        return;
    }
    int16_t found;
    if (!s_scanRunning) {
        // Asynchronous: the task keeps taking events while the radio scans.
        // In the access point postures this turns the station interface on
        // beside the access point; the step ignores its events there.
        found = WiFi.scanNetworks(/*async=*/true);
        if (found == WIFI_SCAN_RUNNING) {
            s_scanRunning = true;
            return;
        }
    } else {
        found = WiFi.scanComplete();
        if (found == WIFI_SCAN_RUNNING) {
            return;
        }
    }
    s_scanRunning = false;
    DomeScanView result = {};
    if (found >= 0) {
        for (int16_t i = 0; i < found; i++) {
            const wifi_ap_record_t* record =
                static_cast<const wifi_ap_record_t*>(WiFi.getScanInfoByIndex(i));
            if (record == nullptr) {
                continue;
            }
            char ssid[kDomeSsidMax + 1];
            memcpy(ssid, record->ssid, kDomeSsidMax);
            ssid[kDomeSsidMax] = '\0';
            domeScanAdd(result, ssid, record->rssi);
        }
        result.have = true;
        result.takenAtMs = nowMs;
    }
    WiFi.scanDelete();
    bool firstFailure = false;
    taskENTER_CRITICAL(&s_mux);
    if (found < 0) {
        // The radio was busy, most often with a join: the last list stays,
        // marked failed, and the route asks for no other for a while.
        firstFailure = !s_scan.failed;
        s_scan.scanning = false;
        s_scan.failed = true;
        s_scan.failedAtMs = nowMs;
    } else {
        s_scan = result;
    }
    taskEXIT_CRITICAL(&s_mux);
    if (firstFailure) {
        PA_LOG_WARN(TAG, "the network scan failed");
    }
}

void logErrorChange(DomeWifiError before) {
    if (s_state.lastError == before || s_state.lastError == DomeWifiError::kNone) {
        return;
    }
    char text[kDomeWifiErrorTextMax];
    domeWifiErrorText(s_state.lastError, s_state.lastReason, text, sizeof(text));
    PA_LOG_WARN(TAG, "joining the network failed: %s", text);
}

// The body's WiFi share, stored as a save would store it, and its copies
// wiped: the slot, and the one taken out of it.
void sharePass() {
    DomeNetChange change;
    taskENTER_CRITICAL(&s_mux);
    const bool pending = s_sharePending;
    if (pending) {
        change = s_share;
        s_sharePending = false;
        domeWipe(&s_share, sizeof(s_share));
    }
    taskEXIT_CRITICAL(&s_mux);
    if (!pending) {
        return;
    }
    const bool stored = domeNetSaveAndJoin(change) == DomeResult::kOk;
    domeWipe(&change, sizeof(change));
    taskENTER_CRITICAL(&s_mux);
    s_shareResult.done++;
    s_shareResult.stored = stored;
    taskEXIT_CRITICAL(&s_mux);
}

void netTask(void*) {
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(kDomeNetTickMs));
        const uint32_t nowMs = millis();
        const DomeWifiError errorBefore = s_state.lastError;

        DomeNetEvent event;
        while (xQueueReceive(s_events, &event, 0) == pdTRUE) {
            act(domeNetOnEvent(s_state, event, nowMs));
        }
        act(domeNetTick(s_state, nowMs));
        logErrorChange(errorBefore);

        bool joinDue = false;
        taskENTER_CRITICAL(&s_mux);
        if (s_joinRequested && (int32_t)(nowMs - s_joinAtMs) >= 0) {
            s_joinRequested = false;
            joinDue = true;
        }
        taskEXIT_CRITICAL(&s_mux);
        if (joinDue) {
            joinSaved(nowMs);
        }

        sharePass();
        scanPass(nowMs);
        lookupPass();

        if (!s_recoveryCleared && nowMs >= kDomeRecoveryStableMs) {
            s_recoveryCleared = true;
            if (domeNetStoreRecoveryCount() != 0 && !domeNetStoreSetRecoveryCount(0)) {
                PA_LOG_WARN(TAG, "the recovery gesture's count could not be cleared");
            }
        }

        const uint32_t dropped = s_eventsDropped.load(std::memory_order_relaxed);
        if (dropped != s_dropsWarned) {
            s_dropsWarned = dropped;
            PA_LOG_WARN(TAG, "%lu WiFi events were dropped", (unsigned long)dropped);
        }

        publishState();
    }
}

bool evaluateRecoveryGesture() {
    WifiRecoveryGestureInput input;
    input.wasPowerOnReset = esp_reset_reason() == ESP_RST_POWERON;
    input.priorCycleCount = domeNetStoreRecoveryCount();
    const WifiRecoveryGestureResult result = wifiEvaluateRecoveryGesture(input);
    if (result.nextCycleCount != input.priorCycleCount &&
        !domeNetStoreSetRecoveryCount(result.nextCycleCount)) {
        PA_LOG_WARN(TAG, "the recovery gesture's count could not be written");
    }
    if (result.recoveryRequested) {
        PA_LOG_WARN(TAG, "network recovery: %u power cycles; hosting %s on its default password",
                    (unsigned)WIFI_RECOVERY_GESTURE_THRESHOLD, kDomeApSsid);
    }
    return result.recoveryRequested;
}

}  // namespace

void domeNetworkBegin() {
    s_events = xQueueCreateStatic(kDomeNetEventQueueDepth, sizeof(DomeNetEvent), s_eventQueueBuffer,
                                  &s_eventQueueStorage);
    s_storeMutex = xSemaphoreCreateMutexStatic(&s_storeMutexStorage);

    domeNetStoreLoad(&s_settings);
    publishSaved(s_settings);
    const DomeWifiPosture posture = domeWifiDecidePosture(s_settings, evaluateRecoveryGesture());
    domeNetBegin(s_state, posture, millis());
    publishState();

    // apx_net is the one store of the network: the driver's own NVS copy
    // would outlive a save here and be joined by anything that starts the
    // station without a config.
    WiFi.persistent(false);
    // The buffer counts platformio.ini's [artoo_envelope] declares reach the
    // driver only with this, before the first WiFi.mode(), as on the body
    // (src/web/web_network_manager_common.cpp).
    WiFi.useStaticBuffers(true);
    WiFi.onEvent(handleWiFiEvent);

    // Before the task starts, so the state has one writer at a time; the
    // events the radio posts meanwhile wait in the queue.
    setRadio(posture, s_settings, millis());
    publishState();

    if (xTaskCreatePinnedToCore(netTask, "DomeNet", kDomeNetTaskStackBytes, nullptr, 1, nullptr, 0) !=
        pdPASS) {
        // Nothing would take the radio's events and start the web server: the
        // dome runs its parts with no network (ADR 0032).
        PA_LOG_ERROR(TAG, "the network task did not start; the dome has no web");
    }
}

void domeNetworkCurrentIp(char* out, size_t outSize) {
    taskENTER_CRITICAL(&s_mux);
    const uint32_t ip = domeNetCurrentIp(s_publishedState);
    taskEXIT_CRITICAL(&s_mux);
    domeIpFormat(ip, out, outSize);
}

void domeNetViewRead(DomeNetView* out) {
    taskENTER_CRITICAL(&s_mux);
    const DomeNetView saved = s_savedView;
    const uint32_t revision = s_savedRevision;
    const DomeNetState state = s_publishedState;
    taskEXIT_CRITICAL(&s_mux);
    *out = domeNetViewWithState(saved, state);
    // A save changes what the event stream shows as much as the network does.
    out->changes += revision;
}

void domeNetStatusRead(DomeWifiStatus* out) {
    DomeNetView view;
    domeNetViewRead(&view);
    const bool hosting = view.posture != DomeWifiPosture::kStation;
    *out = domeWifiStatusOf(view, hosting ? 0 : WiFi.RSSI(), hosting ? WiFi.softAPgetStationNum() : 0);
}

void domeNetScanRead(DomeScanView* out) {
    taskENTER_CRITICAL(&s_mux);
    *out = s_scan;
    taskEXIT_CRITICAL(&s_mux);
}

bool domeNetScanRequest() {
    taskENTER_CRITICAL(&s_mux);
    s_scan.scanning = true;
    taskEXIT_CRITICAL(&s_mux);
    return true;
}

void domeNetMdnsLookupRequest(const char* name) {
    char copy[kDomeMdnsLookupNameMax + 1];
    snprintf(copy, sizeof(copy), "%s", name);
    taskENTER_CRITICAL(&s_mux);
    memcpy(s_lookupName, copy, sizeof(copy));
    s_lookupAsked = true;
    taskEXIT_CRITICAL(&s_mux);
}

void domeNetMdnsLookupsRead(DomeNetLookups* out) {
    taskENTER_CRITICAL(&s_mux);
    *out = s_lookups;
    taskEXIT_CRITICAL(&s_mux);
}

DomeResult domeNetSaveAndJoin(const DomeNetChange& change) {
    if (s_storeMutex == nullptr ||
        xSemaphoreTake(s_storeMutex, pdMS_TO_TICKS(kDomeStoreWaitMs)) != pdTRUE) {
        return DomeResult::kBusy;
    }
    DomeNetSettings next = s_settings;
    const bool networkChanged = domeNetChangeApply(next, change);
    taskENTER_CRITICAL(&s_mux);
    const DomeWifiPosture live = s_publishedState.posture;
    taskEXIT_CRITICAL(&s_mux);
    const bool join =
        domeNetSaveJoins(change, networkChanged, domeWifiDecidePosture(next, false), live);
    const bool stored = domeNetStoreWrite(s_settings, next);
    if (stored) {
        s_settings = next;
    } else {
        // Some keys may have been written: hold what the flash now holds, or,
        // when it cannot be read, what was held before the save.
        DomeNetSettings onFlash;
        if (domeNetStoreLoad(&onFlash)) {
            s_settings = onFlash;
        }
        domeWipe(&onFlash, sizeof(onFlash));
    }
    publishSaved(s_settings);
    domeWipe(&next, sizeof(next));
    xSemaphoreGive(s_storeMutex);

    if (!stored) {
        PA_LOG_WARN(TAG, "the WiFi settings could not be saved");
        return DomeResult::kBusy;
    }
    if (join) {
        taskENTER_CRITICAL(&s_mux);
        s_joinRequested = true;
        s_joinAtMs = millis() + kDomeNetJoinDelayMs;
        taskEXIT_CRITICAL(&s_mux);
    }
    PA_LOG_INFO(TAG, "WiFi settings saved");
    return DomeResult::kOk;
}

bool domeNetShareSave(const DomeNetChange& change) {
    taskENTER_CRITICAL(&s_mux);
    const bool taken = !s_sharePending;
    if (taken) {
        s_share = change;
        s_sharePending = true;
    }
    taskEXIT_CRITICAL(&s_mux);
    return taken;
}

void domeNetShareResultRead(DomeNetShareResult* out) {
    taskENTER_CRITICAL(&s_mux);
    *out = s_shareResult;
    taskEXIT_CRITICAL(&s_mux);
}
