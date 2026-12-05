// =============================================================================
// src/drivers/drive_backend_flipsky_vesc_uart.cpp
//
// The Flipsky Mini V6 MK5 Foot Drive backend over VESC UART (#544): the seam in
// include/drive_backend.h wired to the link in include/vesc_uart_link.h. ESC 1
// is on the drive UART (GPIO 20/21 on firebeetle2), ESC 2 behind it on CAN.
//
// This translation unit is the only place in the drive path that knows the
// feet are two VESCs on a wire. DriveTask above it decides what to send and
// when; the cap, the failsafe zeroing, the latching estop and the 50 Hz zero
// frames are settled before it calls in here. What it adds below the seam is
// the Foot Mixer (include/foot_mixer.h, shared with the R/C PWM backend) and
// the link, both pure; this file is the glue: the UART, the clock, the
// Settings and the log.
//
// The whole file is gated: every env compiles all of src/, and an image
// without the Board Capability Gate links none of this.
// =============================================================================

#include "drive_backend.h"

#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC

#include "component_registry.h"
#include "config_cache.h"  // configCacheReadFootMix(), configCacheVescEsc2CanId()
#include "foot_mixer.h"
#include "logging.h"
#include "vesc_uart_link.h"

#ifdef ARDUINO_ARCH_ESP32
#include <Arduino.h>  // millis()
#include <HardwareSerial.h>
#endif

// The profile must describe this unit: VESC UART, a baud, and -- until #547
// reads the ESCs back -- nothing reported.
static_assert(component_registry_detail::idEquals(kFlipskyVescUartDriveProfile.protocol, "vesc_uart"),
              "the Flipsky Mini V6 MK5 UART profile does not speak vesc_uart: it is not this backend's");
static_assert(kFlipskyVescUartDriveProfile.baud != 0, "the VESC UART backend opens the drive UART");
static_assert(!kFlipskyVescUartDriveProfile.reportsFeedback,
              "this backend decodes no readings yet (#547), so the profile cannot declare feedback");
static_assert(kVescForwardedDutyFrameLen <= DRIVE_BACKEND_FRAME_MAX_BYTES,
              "the forwarded duty frame does not fit the catalogue's frame ceiling");

namespace {

// The link's state: the receiver alone is about 522 B, so it is a static here,
// owned by DriveTask, the only caller of begin() and send() -- never on that
// task's stack.
VescUartLink g_link;

}  // namespace

// Nothing is decoded from the ESCs yet (#547), so nothing is known about a
// current either.
static DriveCurrentReport flipskyVescUartCurrentReport() {
    return DriveCurrentReport::NotReported;
}

#ifdef ARDUINO_ARCH_ESP32
static const char* TAG = "FootVesc";

// What the link logged last, so each change is said once rather than per tick.
static VescUartLinkState g_loggedState = VescUartLinkState::Discovering;
static bool g_loggedTimeout = false;

static size_t uartPortWrite(void* ctx, const uint8_t* data, size_t len) {
    return static_cast<HardwareSerial*>(ctx)->write(data, len);
}

// HardwareSerial::read() waits 0 ticks and returns -1 when nothing has
// arrived, which is VescUartPort's contract.
static int uartPortRead(void* ctx) {
    return static_cast<HardwareSerial*>(ctx)->read();
}

// Says why the link is where it is, once per change.
static void logLinkChange() {
    if (g_link.pingTimeouts > 0 && !g_loggedTimeout) {
        PA_LOG_WARN(TAG,
                    "ESC 1 did not answer the CAN ping within %lu ms - asking again; ESC 1 held at zero, ESC 2 sent nothing",
                    (unsigned long)kVescPingReplyTimeoutMs);
        g_loggedTimeout = true;
    }
    if (g_link.state == g_loggedState) {
        return;
    }
    g_loggedState = g_link.state;
    switch (g_link.state) {
        case VescUartLinkState::Driving:
            PA_LOG_INFO(TAG, "ESC 2 found on CAN id %u - driving both feet",
                        (unsigned)g_link.esc2CanId);
            break;
        case VescUartLinkState::RefusedNoId:
            PA_LOG_ERROR(TAG,
                         "refusing to drive: ESC 1 found no ESC 2 on CAN - ESC 2 may have started after"
                         " ESC 1, so power both off and on to ask again; else check the CAN cable or"
                         " set ESC 2's id, and reboot");
            break;
        case VescUartLinkState::RefusedManyIds:
            PA_LOG_ERROR(TAG,
                         "refusing to drive: ESC 1 found %u ids on CAN (%u, %u%s), not one -"
                         " set ESC 2's id and reboot",
                         (unsigned)g_link.pingIdCount, (unsigned)g_link.pingIds[0],
                         (unsigned)g_link.pingIds[1], g_link.pingIdCount > 2 ? ", ..." : "");
            break;
        case VescUartLinkState::Discovering:
            break;  // only ever the starting state
    }
}

// Opens the drive UART for ESC 1 and starts the link. ESC 2's id is the
// Setting's value now, at DriveTask's start, and not after: the Setting is
// staged at reboot like the member (ADR 0027). Nothing is written here; the
// first send() writes the first duty frame, and the ping when the id is to be
// found.
static void flipskyVescUartBegin(HardwareSerial& uart) {
    uart.begin(kFlipskyVescUartDriveProfile.baud, SERIAL_8N1, PIN_DRIVE_RX, PIN_DRIVE_TX);
    const uint8_t esc2CanIdSetting = configCacheVescEsc2CanId();
    vescUartLinkBegin(&g_link, esc2CanIdSetting);
    g_loggedState = g_link.state;
    g_loggedTimeout = false;
    if (g_link.state == VescUartLinkState::Driving) {
        PA_LOG_INFO(TAG, "ESC 2 on CAN id %u, as set - driving both feet",
                    (unsigned)g_link.esc2CanId);
    } else {
        PA_LOG_INFO(TAG, "finding ESC 2 on CAN - ESC 1 held at zero and ESC 2 sent nothing until it answers");
    }
}

// One duty frame to each ESC, every tick, a zero frame included: (0, 0)
// mixes to (0, 0) in every setting combination. The three Foot Mixer Settings
// and the live speedLimitMax are read here each tick, as the R/C PWM backend
// reads them, which is what makes them Immediate (#541). ESC 1 is the left
// foot and ESC 2 the right; footSwap swaps them.
static void flipskyVescUartSend(HardwareSerial& uart, int16_t speed, int16_t steer) {
    FootMixSettings settings = {};
    int16_t speedLimitMax = 0;
    configCacheReadFootMix(&settings, &speedLimitMax);
    const FootMix feet = footMix(speed, steer, speedLimitMax, settings);
    const VescUartPort port = {&uart, uartPortWrite, uartPortRead};
    vescUartLinkTick(&g_link, port, millis(), feet.left, feet.right);
    logLinkChange();
}

// The profile declares no feedback, so DriveTask never calls this; it is
// here because a row's pointers are never null. The link reads ESC 1's
// replies inside send().
static bool flipskyVescUartPollFeedback(HardwareSerial& /*uart*/, DriveFeedback* /*out*/) {
    return false;
}
#endif  // ARDUINO_ARCH_ESP32

const DriveBackend kFlipskyVescUartDriveBackend = {
    .profile = &kFlipskyVescUartDriveProfile,
    .currentReport = flipskyVescUartCurrentReport,
#ifdef ARDUINO_ARCH_ESP32
    .begin = flipskyVescUartBegin,
    .send = flipskyVescUartSend,
    .pollFeedback = flipskyVescUartPollFeedback,
#endif
};

#endif  // PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
