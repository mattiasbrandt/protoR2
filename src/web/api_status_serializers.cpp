// =============================================================================
// src/web/api_status_serializers.cpp
//
// JSON serialization helpers for WiFi, health and serial-link status, plus
// the state-capture ("Zone Snapshot", ADR 0036) functions behind them.
//
// The format*Json() functions are pure - no globals, no Arduino, no FreeRTOS -
// and unchanged in shape: they still take plain scalars and own the JSON
// layout. The capture*Snapshot() functions below them DO read RobotState (via
// robotStateMux) and the config cache; they exist so src/web/api_status.cpp's
// REST handlers and src/console/console_module.cpp's Console executors read
// state through the exact same function instead of two copies that can drift
// apart. This file is in the native test build filter (platformio.ini), so
// both the format and the capture halves are host-testable.
// =============================================================================

#include "api_status.h"

#include <cstdio>
#include <cstring>

#ifdef ARDUINO
#include <Arduino.h>
#else
// Native test build: esp_reset_reason()'s return type. <esp_system.h> does
// not exist on the native toolchain (device builds get it transitively
// through <Arduino.h> above); src/native_test_stubs.cpp defines the real
// esp_reset_reason() symbol this links against, from its own private copy of
// this enum (not exported via any header), so this TU needs its own
// declaration too - the same shape src/web/web_network_bootstrap.cpp already
// uses for the identical constraint. millis() needs no such declaration
// here: include/robot_state.h and include/web_server.h below already pull in
// <Arduino.h> (the native stub, test/stubs/include/Arduino.h) unconditionally.
enum esp_reset_reason_t {
    ESP_RST_UNKNOWN = 0,
    ESP_RST_POWERON = 1,
    ESP_RST_EXT = 2,
    ESP_RST_SW = 3,
    ESP_RST_PANIC = 4,
    ESP_RST_INT_WDT = 5,
    ESP_RST_TASK_WDT = 6,
    ESP_RST_WDT = 7,
    ESP_RST_DEEPSLEEP = 8,
    ESP_RST_BROWNOUT = 9,
    ESP_RST_SDIO = 10,
};
esp_reset_reason_t esp_reset_reason();
#endif

#include "config.h"
#include "config_cache.h"
#include "dome_link.h"
#include "heap_reading.h"
#include "reset_reason.h"
#include "robot_state.h"
#include "web_admission.h"
#include "web_event_stream.h"
#include "web_network_manager.h"
#include "web_server.h"

WiFiConnectivityFields deriveWiFiConnectivityFields(bool apEnabled, bool staConnected,
                                                    unsigned int apStationCount, long staRssi) {
    WiFiConnectivityFields fields{};
    fields.wifiConnected = apEnabled || staConnected;
    fields.wifiClientConnected = apEnabled && apStationCount > 0U;
    fields.wifiRssi = staConnected ? staRssi : 0;
    return fields;
}

void formatWifiJson(char* buf, size_t bufSize, const char* apSsid, const char* apIp,
                    bool staEnabled, bool staConnected, const char* staIp, const char* staSsid,
                    long wifiRssi, bool networkRecovery) {
    snprintf(buf, bufSize,
             "{\"apSsid\":\"%s\",\"apIp\":\"%s\",\"staEnabled\":%s,\"staConnected\":%s,\"staIp\":"
             "\"%s\",\"staSsid\":\"%s\",\"wifiRssi\":%ld,\"networkRecovery\":%s}",
             apSsid, apIp, staEnabled ? "true" : "false", staConnected ? "true" : "false", staIp,
             staSsid, wifiRssi, networkRecovery ? "true" : "false");
}

const char* wifiStatusApSsid(const char* activeApSsid) {
    if (activeApSsid != nullptr && activeApSsid[0] != '\0') {
        return activeApSsid;
    }
    return WIFI_AP_SSID;
}

void formatSerialJson(char* buf, size_t bufSize, const char* driveLabel, const char* driveName,
                      const char* soundLabel, const char* domeLabel, bool domeLinkActive,
                      unsigned long domeHbRx, unsigned long bodyHbTx) {
    // The labels arrive from the caller, read off the running board - see the
    // declaration in api_status.h for why they are not literals here. S0 keeps
    // one: USB debug serial is not a Component, include/component_labels.inc
    // declares no label for it on any board, so there is nothing to read. That
    // gap is the remaining one in this response.
    //
    // driveName goes in unescaped, as the labels do: it is a Component Registry
    // name (include/component_registry.inc), a compile-time literal with no
    // quote or backslash in it.
    snprintf(buf, bufSize,
             "{"
             "\"debug\":{\"label\":\"S0\",\"name\":\"ESP debug\",\"active\":true,\"note\":\"USB "
             "debug serial\"},"
             "\"hoverboard\":{\"label\":\"%s\",\"name\":\"%s\",\"active\":true,"
             "\"hardwareRequired\":true,\"note\":\"Firmware path active; full behaviour needs the "
             "Foot Drive wired\"},"
             "\"sound\":{\"label\":\"%s\",\"name\":\"Sound\",\"active\":false,\"hardwareRequired\":"
             "true,\"note\":\"Needs a supported sound module wired and switched on\"},"
             "\"dome\":{\"label\":\"%s\",\"name\":\"" DOME_SERIAL_LINK_NAME
             "\",\"active\":%s,\"heartbeatRx\":%"
             "lu,\"heartbeatTx\":%lu,\"hardwareRequired\":"
             "true,\"note\":\"" DOME_SERIAL_LINK_NOTE
             "\"}"
             "}",
             driveLabel != nullptr ? driveLabel : "", driveName != nullptr ? driveName : "",
             soundLabel != nullptr ? soundLabel : "", domeLabel != nullptr ? domeLabel : "",
             domeLinkActive ? "true" : "false", domeHbRx, bodyHbTx);
}

void formatHealthJson(char* buf, size_t bufSize, bool estop, bool sbusSignalLost,
                      bool sbusHwFailsafe, bool webControlEnabled, bool wifiConnected,
                      bool wifiClientConnected, bool fsReady, unsigned long heapFree,
                      unsigned long heapMin, unsigned long heapLargestBlock,
                      unsigned long heapLargest8bit, unsigned long allocBlocks,
                      int httpSocketsOpen, unsigned sseClients, long wifiRssi,
                      unsigned long uptimeMs, const char* resetReason) {
    snprintf(buf, bufSize,
             "{\"estop\":%s,\"sbusSignalLost\":%s,\"sbusHwFailsafe\":%s,\"webControlEnabled\":%s,"
             "\"wifiConnected\":%s,\"wifiClientConnected\":%s,\"littleFsReady\":%s,"
             "\"heapFree\":%lu,\"heapMin\":%lu,\"heapLargestBlock\":%lu,\"heapLargest8bit\":%lu,"
             "\"allocBlocks\":%lu,\"httpSocketsOpen\":%d,\"sseClients\":%u,"
             "\"wifiRssi\":%ld,\"uptimeMs\":%lu,\"resetReason\":\"%s\"}",
             estop ? "true" : "false", sbusSignalLost ? "true" : "false",
             sbusHwFailsafe ? "true" : "false", webControlEnabled ? "true" : "false",
             wifiConnected ? "true" : "false", wifiClientConnected ? "true" : "false",
             fsReady ? "true" : "false", heapFree, heapMin, heapLargestBlock, heapLargest8bit,
             allocBlocks, httpSocketsOpen, sseClients, wifiRssi, uptimeMs, resetReason);
}

// =============================================================================
// State-capture ("Zone Snapshot", ADR 0036) functions
// =============================================================================

void captureHealthSnapshot(HealthSnapshot* out) {
    if (out == nullptr) {
        return;
    }
    *out = HealthSnapshot{};

    FailsafeDiagnostics diag = {};
    taskENTER_CRITICAL(&robotStateMux);
    copyFailsafeDiagnosticsLocked(&diag);
    out->webControlEnabled = robotState.webControlEnabled;
    taskEXIT_CRITICAL(&robotStateMux);
    out->estop = diag.estop;
    out->sbusSignalLost = diag.sbusSignalLost;
    out->sbusHwFailsafe = diag.sbusHwFailsafe;

    WifiConnectivityStatus connectivity = networkManagerQueryConnectivity();
    out->wifiConnected = connectivity.wifiConnected;
    out->wifiClientConnected = connectivity.wifiClientConnected;
    out->wifiRssi = connectivity.wifiRssi;

    out->littleFsReady = webLittleFsMounted();

    // #225: uptime and reset reason, the same on both build types - millis()
    // and esp_reset_reason() are each a real device call or a settable
    // native stub (src/native_test_stubs.cpp), as the heap reading below is
    // too. resetReasonName() returns a static string literal, so this is a
    // pointer copy, not an allocation.
    out->uptimeMs = millis();
    out->resetReason = resetReasonName(esp_reset_reason());

    // The Internal Data Heap, the same reading /api/status publishes under
    // these three keys (include/heap_reading.h). The native build's stand-in
    // is settable through include/heap_reading_test_hooks.h.
    const HeapInternalDataReading dataHeap = heapReadInternalData();
    out->heapFree = dataHeap.free;
    out->heapMin = dataHeap.minEver;
    out->heapLargestBlock = dataHeap.largest;
    // The Buffer Reading beside it, so the serial record carries the figure
    // admission sheds requests by when HTTP cannot answer.
    out->heapLargest8bit = heapReadBufferLargest();
    // The allocated block count, from the same mask. heap_caps_get_info()
    // walks the heap like the largest-block reading above; both doors that
    // call this run on core 0, and nothing on core 1 does.
    HeapInternalDataInfo dataHeapInfo = {};
    heapReadInternalDataInfo(&dataHeapInfo);
    out->allocBlocks = dataHeapInfo.allocatedBlocks;

    // The server's sockets and event streams, read here, outside the
    // robotState section above: webEventStreamClientCount() takes its own
    // s_streamMux and must not nest inside another critical section.
    // g_webSocketsOpen is the admission census's published figure.
    out->httpSocketsOpen = g_webSocketsOpen;
    out->sseClients = (unsigned)webEventStreamClientCount();
}

void captureWifiStatusSnapshot(WifiStatusSnapshot* out) {
    if (out == nullptr) {
        return;
    }
    *out = WifiStatusSnapshot{};

    WifiConnectivityStatus connectivity = networkManagerQueryConnectivity();
    WifiConfig activeWifi = {};
    configCacheReadActiveWifi(&activeWifi);

    snprintf(out->apSsid, sizeof(out->apSsid), "%s", wifiStatusApSsid(activeWifi.ap_ssid));
    snprintf(out->apIp, sizeof(out->apIp), "%s", connectivity.apIp);
    out->staEnabled = connectivity.staEnabled;
    out->staConnected = connectivity.staConnected;
    snprintf(out->staIp, sizeof(out->staIp), "%s", connectivity.staIp);
    snprintf(out->staSsid, sizeof(out->staSsid), "%s", connectivity.staSsid);
    out->wifiRssi = connectivity.wifiRssi;
    out->networkRecovery = configCacheReadActiveWifiRecovery();
}

void captureDomeStatusSnapshot(DomeStatusSnapshot* out) {
    if (out == nullptr) {
        return;
    }
    *out = DomeStatusSnapshot{};

    ConfigSnapshot cfg = {};
    configCacheRead(&cfg);
    taskENTER_CRITICAL(&robotStateMux);
    out->domeTargetSpeed = robotState.domeTargetSpeed;
    taskEXIT_CRITICAL(&robotStateMux);
    out->domeEnabled = cfg.system.enable_dome_esc;
    out->bearing = domeBearingRead();
}

void captureServoOutputCommanded(ServoOutputDriver driver, uint8_t channel,
                                 ServoOutputCommandedSnapshot* out) {
    if (out == nullptr) {
        return;
    }
    *out = ServoOutputCommandedSnapshot{};

    // Asked by address, like everything else on the servo path (#444): an
    // address ServoTask has no slot for answers a zero-filled position, which
    // is an Output nothing has driven - no pulse, limp since boot.
    const ServoCommandedPosition commanded = servoCommandedOf({driver, channel});

    // The nudge count travels whatever the pulse state: a discovery run reads
    // it before it asks and compares afterwards, and a refused nudge on an
    // output with no pulse still counts as ended (#363).
    out->nudgesDone = commanded.nudgesDone;

    // No pulse, no position: the widths of an output nobody has driven are not
    // a place it stands, so they are not handed on. Why there is none travels
    // instead (#364): a surface says "pulses off" and "the estop let go"
    // differently.
    if (!commanded.pulsing) {
        out->limp = commanded.limp;
        return;
    }
    out->held = commanded.held;
    out->pulsing = true;
    out->nowUs = commanded.nowUs;
    out->targetUs = commanded.targetUs;
}

void captureDomeSerialLinkSnapshot(DomeSerialLinkSnapshot* out) {
    if (out == nullptr) {
        return;
    }
    *out = DomeSerialLinkSnapshot{};

    out->active = domeConnected();
    taskENTER_CRITICAL(&robotStateMux);
    out->heartbeatRx = (unsigned long)robotState.domeHbRx;
    out->heartbeatTx = (unsigned long)robotState.bodyHbTx;
    taskEXIT_CRITICAL(&robotStateMux);
}
