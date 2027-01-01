// =============================================================================
// astropixels/src/update/dome_ota.cpp
//
// ArduinoOTA on the dome (dome_ota.h).
// =============================================================================

#include "dome_ota.h"

#include <Arduino.h>
#include <ArduinoOTA.h>
#include <Update.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "dome_update.h"
#include "heap_reading.h"
#include "logging.h"

static const char* TAG = "ArduinoOTA";

namespace {

// The body's ESP32 ArduinoOTA figure (include/task_stack_figures.h), not yet
// measured for this task.
constexpr uint32_t kDomeOtaTaskStackBytes = 4096;
constexpr int kDomeOtaReceiveTimeoutMs = 15000;
// The name ArduinoOTA takes. Its own mDNS stays off: the network task answers
// for this name while the dome is on a network.
constexpr char kDomeOtaHostname[] = "astropixelsplus";
// Not a secret: it is in this public repository, and tools/ota_upload.py sends
// it for an `astropixels` target (ota_board_guard.DOME_OTA_PASSWORD). It only
// turns away a push that did not come through that tool, such as a plain
// `pio run -t upload` of a body env aimed at 192.168.4.1, which is also the
// body's access point address.
constexpr char kDomeOtaPassword[] = "protor2astropixels";

volatile bool s_active = false;
bool s_opened = false;
uint8_t s_lastLoggedPct = 255;
bool s_started = false;

void logHeapCheckpoint(const char* label) {
    const HeapInternalDataReading heap = heapReadInternalData();
    PA_LOG_INFO(TAG, "%s heap free=%lu min=%lu largest8bit=%lu", label, (unsigned long)heap.free,
                (unsigned long)heap.minEver, (unsigned long)heapReadBufferLargest());
}

void otaTask(void*) {
    // Let the WiFi event that started this task finish first.
    vTaskDelay(pdMS_TO_TICKS(500));

    ArduinoOTA.setHostname(kDomeOtaHostname);
    ArduinoOTA.setMdnsEnabled(false);
    ArduinoOTA.setTimeout(kDomeOtaReceiveTimeoutMs);
    ArduinoOTA.setPassword(kDomeOtaPassword);
    ArduinoOTA.onStart([]() {
        const bool firmware = ArduinoOTA.getCommand() == U_FLASH;
        if (firmware) {
            domeUpdateNoteOtherSlotWritten();
        }
        s_active = true;
        s_lastLoggedPct = 255;
        PA_LOG_INFO(TAG, "start: %s", firmware ? "firmware" : "filesystem");
        logHeapCheckpoint("start");
    });
    ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
        if (total == 0) {
            return;
        }
        uint8_t pct = (uint8_t)((progress * 100U) / total);
        if (pct > 100U) {
            pct = 100U;
        }
        if (s_lastLoggedPct == 255 || pct == 100U || pct >= (uint8_t)(s_lastLoggedPct + 10U)) {
            s_lastLoggedPct = pct;
            const HeapInternalDataReading heap = heapReadInternalData();
            PA_LOG_INFO(TAG, "progress %u%% heap free=%lu min=%lu largest8bit=%lu", (unsigned)pct,
                        (unsigned long)heap.free, (unsigned long)heap.minEver,
                        (unsigned long)heapReadBufferLargest());
        }
    });
    ArduinoOTA.onEnd([]() {
        if (ArduinoOTA.getCommand() == U_FLASH) {
            domeUpdateNoteSlotsSwitchedByUpload();
        }
        logHeapCheckpoint("complete");
        s_active = false;
        s_lastLoggedPct = 255;
        PA_LOG_INFO(TAG, "complete");
    });
    ArduinoOTA.onError([](ota_error_t error) {
        logHeapCheckpoint("error");
        s_active = false;
        s_lastLoggedPct = 255;
        PA_LOG_ERROR(TAG, "error: %d update=%u %s", (int)error, (unsigned)Update.getError(),
                     Update.errorString());
    });
    // ArduinoOTA begins writing before any callback runs (_runUpdate() calls
    // Update.begin() first), so it cannot refuse a push: it is opened only once
    // this image is not pending, and not serviced after a switch this start,
    // except to finish a push already running (domeUpdateOtaMayRun()).
    for (;;) {
        const bool mayRun = domeUpdateOtaMayRun();
        if (mayRun && !s_opened) {
            ArduinoOTA.begin();
            s_opened = true;
            PA_LOG_INFO(TAG, "ready on port 3232");
        }
        if (s_opened && (mayRun || s_active)) {
            ArduinoOTA.handle();
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

}  // namespace

void domeOtaBegin() {
    if (s_started) {
        return;
    }
    s_started = true;
    if (xTaskCreatePinnedToCore(otaTask, "ArduinoOTA", kDomeOtaTaskStackBytes, nullptr, 1, nullptr,
                                0) != pdPASS) {
        PA_LOG_ERROR(TAG, "the OTA task did not start; make ota cannot reach this dome");
    }
}

bool domeOtaActive() {
    return s_active;
}
