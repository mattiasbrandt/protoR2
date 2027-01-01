// =============================================================================
// astropixels/src/dome_log.cpp
//
// The dome's Log Ring and its readers: what include/logging.h and
// include/log_ring_access.h ask each firmware to define.
//
// Every line goes to the ring once, under its critical section, and then
// straight out on USB serial: the dome has no Console task to drain the ring,
// as the body has none before its Console binds (ADR 0039).
//
// The ring is sized once, in setup(), from the boot log level: 20 lines of
// LOG_LINE_MAX at WARN, the dome's default (include/log_buffer.h), plus the
// GET /api/logs body beside it. A failed allocation keeps the serial copy and
// leaves /api/logs answering 503, which its handler already does.
// =============================================================================

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <stdlib.h>
#include <string.h>

#include "dome_log.h"
#include "log_buffer.h"
#include "log_ring_access.h"
#include "logging.h"

namespace {

portMUX_TYPE s_logMux = portMUX_INITIALIZER_UNLOCKED;
LogBuffer s_ring = {};
char* s_logsBody = nullptr;
size_t s_logsBodySize = 0;

}  // namespace

// No runtime log level on the dome yet: the boot default is the level.
uint8_t configCurrentLogLevel() {
    return PA_LOG_LEVEL;
}

void paLogInit() {
    const size_t lines = logRingLinesForLevel(configCurrentLogLevel());
    char(*storage)[LOG_LINE_MAX] = (char(*)[LOG_LINE_MAX])malloc(lines * LOG_LINE_MAX);
    char* body = (char*)malloc(lines * LOG_LINE_MAX + 1);
    if (storage == nullptr || body == nullptr) {
        free(storage);
        free(body);
        PA_LOG_ERROR("log", "ring alloc failed (%u lines); lines go to serial only",
                     (unsigned)lines);
        return;
    }
    taskENTER_CRITICAL(&s_logMux);
    logBufferInit(&s_ring, storage, lines);
    s_logsBody = body;
    s_logsBodySize = lines * LOG_LINE_MAX + 1;
    taskEXIT_CRITICAL(&s_logMux);
}

void paLogLine(const char* line) {
    if (line == nullptr) {
        return;
    }
    taskENTER_CRITICAL(&s_logMux);
    logBufferAppend(&s_ring, line);
    taskEXIT_CRITICAL(&s_logMux);
    // Outside the critical section, so a slow wire never holds the ring. Each
    // print is one locked UART write, so a line from another task can land
    // only between this line and its line break.
    Serial.println(line);
}

char* recentLogsBodyBuffer(size_t* size) {
    if (s_logsBody == nullptr) {
        *size = 0;
        return nullptr;
    }
    *size = s_logsBodySize;
    return s_logsBody;
}

size_t copyRecentLogs(char* buffer, size_t bufferSize) {
    taskENTER_CRITICAL(&s_logMux);
    const size_t used = logBufferCopy(&s_ring, buffer, bufferSize);
    taskEXIT_CRITICAL(&s_logMux);
    return used;
}

bool domeLogNextLine(uint32_t* cursor, char* out, size_t outSize) {
    taskENTER_CRITICAL(&s_logMux);
    const bool copied = s_ring.lines != nullptr &&
                        logBufferDrainNext(&s_ring, cursor, out, outSize, nullptr);
    taskEXIT_CRITICAL(&s_logMux);
    return copied;
}
