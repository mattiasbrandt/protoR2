// =============================================================================
// astropixels/src/health/tasks.cpp
//
// The dome's task list and its stack readings (tasks.h).
// =============================================================================

#include "tasks.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "../link/dome_link.h"
#include "../net/dome_net.h"
#include "../update/dome_ota.h"
#include "../web/events.h"
#include "web_server_psychic.h"

// loopTask and httpd are created by the framework, not by astropixels/src/:
// loopTask by the Arduino core (cores/esp32/main.cpp), sized by
// getArduinoLoopTaskStackSize(), and the web server task by esp_http_server.
const DomeTaskEntry kDomeTaskNames[kDomeTaskCount] = {
    {"loopTask", (uint32_t)getArduinoLoopTaskStackSize()},
    {"httpd", kWebServerTaskStackBytes},
    {"WebEvents", kDomeEventsTaskStackBytes},
    {"DomeNet", kDomeNetTaskStackBytes},
    {"DomeLink", kDomeLinkTaskStackBytes},
    {"ArduinoOTA", kDomeOtaTaskStackBytes},
};

void domeHealthReadStacks(DomeStackReading (&out)[kDomeTaskCount]) {
    for (size_t i = 0; i < kDomeTaskCount; i++) {
        DomeStackReading& r = out[i];
        r = {};
        r.name = kDomeTaskNames[i].name;
        r.stackBytes = kDomeTaskNames[i].stackBytes;
        // Looked up each time rather than kept: a task that has not started
        // yet is found once it has, and none of the dome's tasks ends.
        TaskHandle_t task = xTaskGetHandle(r.name);
        if (task == nullptr) {
            continue;
        }
        // The high-water mark counts StackType_t, which is one byte on this
        // port (portmacro.h portSTACK_TYPE uint8_t); the multiply keeps the
        // figure in bytes on a port where it is not.
        r.freeBytes = (uint32_t)uxTaskGetStackHighWaterMark(task) * (uint32_t)sizeof(StackType_t);
        r.read = true;
    }
}
