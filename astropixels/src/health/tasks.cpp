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

// The Arduino core's fallback for this flag is in its main.cpp, not a header,
// so without the flag the table below could not name loopTask's size.
#ifndef ARDUINO_LOOP_STACK_SIZE
#error "ARDUINO_LOOP_STACK_SIZE comes from the build flags (platformio.ini [flags_base])"
#endif

// loopTask and httpd are created by the framework, not by astropixels/src/:
// loopTask by the Arduino core (cores/esp32/main.cpp), at
// getArduinoLoopTaskStackSize(), which returns the ARDUINO_LOOP_STACK_SIZE
// build flag (platformio.ini [flags_base]) unless a sketch overrides it, and
// the dome does not; the web server task by esp_http_server. The flag keeps
// this table a constant, out of RAM.
const DomeTaskEntry kDomeTaskNames[kDomeTaskCount] = {
    {"loopTask", ARDUINO_LOOP_STACK_SIZE},
    {"httpd", kWebServerTaskStackBytes},
    {"WebEvents", kDomeEventsTaskStackBytes},
    {"DomeNet", kDomeNetTaskStackBytes},
    {"DomeLink", kDomeLinkTaskStackBytes},
    {"ArduinoOTA", kDomeOtaTaskStackBytes},
};

namespace {

// Each task's handle once found. xTaskGetHandle() walks every task list
// inside the kernel lock (FreeRTOS-Kernel tasks.c), so it is asked only until
// the task is there: none of the dome's tasks ends, so a handle found stays
// good. Two tasks read stacks (the refresh and the detail), hence the atomics.
TaskHandle_t s_handles[kDomeTaskCount] = {};

}  // namespace

void domeHealthReadStacks(DomeStackReading (&out)[kDomeTaskCount]) {
    for (size_t i = 0; i < kDomeTaskCount; i++) {
        DomeStackReading& r = out[i];
        r = {};
        r.name = kDomeTaskNames[i].name;
        r.stackBytes = kDomeTaskNames[i].stackBytes;
        TaskHandle_t task = __atomic_load_n(&s_handles[i], __ATOMIC_ACQUIRE);
        if (task == nullptr) {
            task = xTaskGetHandle(r.name);
            if (task == nullptr) {
                continue;
            }
            __atomic_store_n(&s_handles[i], task, __ATOMIC_RELEASE);
        }
        // The high-water mark counts StackType_t, which is one byte on this
        // port (portmacro.h portSTACK_TYPE uint8_t); the multiply keeps the
        // figure in bytes on a port where it is not.
        r.freeBytes = (uint32_t)uxTaskGetStackHighWaterMark(task) * (uint32_t)sizeof(StackType_t);
        r.read = true;
    }
}
