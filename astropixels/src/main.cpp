// =============================================================================
// astropixels/src/main.cpp
//
// protoR2astropixels, the Dome Controller firmware (ADR 0072), for the
// AstroPixels board.
//
// Safe start, in this order: the owner loop goes on the task watchdog, then
// every servo controller is told to let go before any other I2C write, and
// only then does anything else start. Nothing moves at power-up, and a hang
// later restarts the ESP32 and releases again.
// =============================================================================

#include <Arduino.h>
#include <Wire.h>
#include <esp_system.h>
#include <esp_task_wdt.h>

#include "dome_board.h"
#include "link/dome_link.h"
#include "net/dome_net.h"
#include "failed_alloc_tracker.h"
#include "failsafe_boot_twdt.h"
#include "logging.h"
#include "owner_loop.h"
#include "pca9685_regs.h"
#include "reset_reason.h"
#include "servo/boot_release.h"
#include "update/dome_update.h"
#include "web/events.h"

#ifndef PA_FIRMWARE_VERSION
#define PA_FIRMWARE_VERSION "v0.0.0-dev"
#endif

static const char* TAG = "main";

namespace {

bool wireWriteRegister(uint8_t address, uint8_t reg, uint8_t value) {
    Wire.beginTransmission(address);
    Wire.write(reg);
    Wire.write(value);
    return Wire.endTransmission() == 0;
}

}  // namespace

void setup() {
    // First, before I2C and WiFi: this task, which becomes the owner loop, is
    // on the task watchdog, so a hang anywhere from here on restarts the
    // ESP32. The framework's watchdog is already running (5 s, panic on
    // expiry); this only subscribes the task. It is fed through setup() and on
    // every pass of the loop.
    esp_task_wdt_add(nullptr);

    Serial.begin(115200);
    paLogInit();

    // Nothing moves at start. I2C at the dome's clock, with a bus timeout so a
    // controller holding the bus cannot hold the boot.
    Wire.begin(DOME_I2C_SDA_PIN, DOME_I2C_SCL_PIN, DOME_I2C_CLOCK_HZ);
    Wire.setTimeOut(PCA9685_BUS_TIMEOUT_MS);
    // The default controller list only, until the settings store adds the
    // stored list and the everFitted set (boot_release.h).
    DomeReleaseEntry releaseList[kDomeReleaseListMax];
    const size_t releaseCount =
        domeBootReleaseList(kDomeDefaultControllers, kDomeDefaultControllerCount, nullptr, 0,
                            nullptr, 0, releaseList, kDomeReleaseListMax);
    domeBootRelease(releaseList, releaseCount, wireWriteRegister);
    esp_task_wdt_reset();

    PA_LOG_INFO(TAG, "protoR2astropixels %s boot begin", PA_FIRMWARE_VERSION);
    const esp_reset_reason_t resetReason = esp_reset_reason();
    PA_LOG_INFO(TAG, "reset_reason=%s (%d)", resetReasonName(resetReason), (int)resetReason);
    if (bootWatchdogResetDecision(resetReason)) {
        PA_LOG_WARN(TAG, "restarted by the watchdog (%s); the servo controllers were told to let go",
                     resetReasonName(resetReason));
    }

    failedAllocTrackerInit();
    domeOwnerBegin();
    domeUpdateBegin();
    esp_task_wdt_reset();
    domeEventsBegin();
    domeNetworkBegin();
    domeLinkBegin();
    esp_task_wdt_reset();
}

void loop() {
    domeOwnerPass();
}
