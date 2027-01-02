// =============================================================================
// astropixels/src/update/dome_ota.h
//
// ArduinoOTA on the dome, for `make ota`: port 3232, reached by IP, or as
// astropixelsplus.local while the dome is on a network (the network task runs
// mDNS, astropixels/src/net/dome_net.h; ArduinoOTA's own stays off).
// The dome's copy of the body's otaServiceTask (src/web/web_server.cpp), with
// the same logging. ArduinoOTA writes whatever it is sent and never passes the
// upload handler's identity check, so tools/ota_upload.py's image check is the
// only guard on this path. A pushed image proves itself like an uploaded one.
//
// It opens only once the running image is not pending, and takes nothing after
// a switch this start (dome_update.h domeUpdateOtaMayRun()). It asks a fixed
// password, which only stops a push that did not come through
// tools/ota_upload.py.
// =============================================================================
#pragma once

#include <stdint.h>

// The body's ESP32 ArduinoOTA figure (include/task_stack_figures.h), not yet
// measured for this task.
constexpr uint32_t kDomeOtaTaskStackBytes = 4096;

// The WiFi event path, beside the web server's start: starts the OTA task once.
void domeOtaBegin();

// A push is being received. The event stream pauses for it. Any task.
bool domeOtaActive();
