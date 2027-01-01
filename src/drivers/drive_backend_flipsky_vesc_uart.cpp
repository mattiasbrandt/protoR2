// =============================================================================
// src/drivers/drive_backend_flipsky_vesc_uart.cpp
//
// The Flipsky Mini V6 MK5 Foot Drive backend over VESC UART (#544): the seam in
// include/drive_backend.h wired to the link in include/vesc_uart_link.h. ESC 1
// is on the drive UART (GPIO 20/21 on firebeetle2), ESC 2 behind it on CAN.
// Both are read back (#547): their timeout settings, said once in the log,
// their kill-switch and timeout state, said on each change, and their
// telemetry, handed to DriveTask as this row's feedback.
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
#include "config_cache.h"  // configCacheReadFootMix(), configCacheVescEsc2CanId(), configCacheVescPolePairs(),
                           // configCacheVescMaxDutyPct()
#include "foot_mixer.h"
#include "logging.h"
#include "vesc_uart_link.h"

#ifdef ARDUINO_ARCH_ESP32
#include <Arduino.h>  // millis()
#include <HardwareSerial.h>
#include <math.h>   // lroundf
#include <stdio.h>  // snprintf
#endif

// The profile must describe this unit: VESC UART, a baud, and feedback, which
// the ESCs' telemetry is (#547).
static_assert(component_registry_detail::idEquals(kFlipskyVescUartDriveProfile.protocol, "vesc_uart"),
              "the Flipsky Mini V6 MK5 UART profile does not speak vesc_uart: it is not this backend's");
static_assert(kFlipskyVescUartDriveProfile.baud != 0, "the VESC UART backend opens the drive UART");
static_assert(kFlipskyVescUartDriveProfile.reportsFeedback,
              "this backend decodes the ESCs' telemetry (#547): without feedback declared, DriveTask"
              " never asks for it");
static_assert(kVescForwardedDutyFrameLen <= DRIVE_BACKEND_FRAME_MAX_BYTES,
              "the forwarded duty frame does not fit the catalogue's frame ceiling");

namespace {

// The link's state: the receiver alone is about 522 B, so it is a static here,
// owned by DriveTask, the only caller of begin(), send() and pollFeedback() --
// never on that task's stack.
VescUartLink g_link;

// Set once begin() has started the link. DriveTask never calls begin() when
// the Foot Drive was switched off at boot, and g_link then still reads as
// discovering: without this, GET /api/status would say "finding" for a link
// that never started (#555). Stored after the link is set up, with release,
// and loaded with acquire, so a web task that sees it set sees the link's
// first state too.
bool g_linkStarted = false;

}  // namespace

// Every telemetry reply carries both motor currents (kVescSelectiveDriveMask
// bit 2), so a current is reported from the first reply on. Read from any
// task without a lock, as include/drive_backend.h allows: valuesSeen is one
// byte the link sets once and never clears until the next begin().
static DriveCurrentReport flipskyVescUartCurrentReport() {
    return g_link.esc[kVescEsc1].valuesSeen ? DriveCurrentReport::Reported : DriveCurrentReport::Unknown;
}

// The link's state as GET /api/status's footDrive.link word (#555), or
// nullptr -- no "link" key -- until begin() has started the link. Read from
// the web tasks without a lock, as currentReport above: state and
// waitingForBoth are one byte each, written by the drive tick.
static const char* flipskyVescUartLinkWord() {
    if (!__atomic_load_n(&g_linkStarted, __ATOMIC_ACQUIRE)) {
        return nullptr;
    }
    return vescUartLinkWord(g_link);
}

// Whether the last tick held both feet at zero (vescUartLinkFeetHeld()).
// Called by DriveTask only, after send(), on the link it owns.
static bool flipskyVescUartFeetHeld() {
    return vescUartLinkFeetHeld(g_link);
}

#ifdef ARDUINO_ARCH_ESP32
static const char* TAG = "FootVesc";

// What the link logged last, so each change is said once rather than per tick.
static VescUartLinkState g_loggedState = VescUartLinkState::Discovering;
static bool g_loggedTimeout = false;
static bool g_loggedEmptyReply = false;
static bool g_loggedWaiting = true;  // in Driving, both feet start held until both ESCs answer
static VescAppconfVerdict g_loggedAppconf[kVescEscCount];
static bool g_loggedKill[kVescEscCount];
static bool g_loggedEscTimeout[kVescEscCount];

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
    if (g_link.pingEmptyReplies > 0 && !g_loggedEmptyReply) {
        PA_LOG_WARN(TAG,
                    "ESC 1 found no ESC 2 on CAN yet - asking again for up to %lu s; ESC 1 held at zero,"
                    " ESC 2 sent nothing",
                    (unsigned long)(kVescEsc2SearchWindowMs / 1000));
        g_loggedEmptyReply = true;
    }
    if (g_link.state == g_loggedState) {
        return;
    }
    g_loggedState = g_link.state;
    switch (g_link.state) {
        case VescUartLinkState::Driving:
            PA_LOG_INFO(TAG, "ESC 2 found on CAN id %u - both feet held at zero until both ESCs answer",
                        (unsigned)g_link.esc2CanId);
            break;
        case VescUartLinkState::RefusedNoId:
            PA_LOG_ERROR(TAG,
                         "refusing to drive: ESC 1 found no ESC 2 on CAN in %lu s of asking - check"
                         " ESC 2's power and the CAN cable, then power both ESCs off and on and"
                         " reboot; or set ESC 2's id and reboot",
                         (unsigned long)(kVescEsc2SearchWindowMs / 1000));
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

// A brake current in amps as text with one decimal, written with integers
// only. This runs in DriveTask on Core 1, and a float conversion (%f) in
// newlib allocates on a task's first use (_dtoa_r) and asserts if that
// fails: the drive loop takes no heap. The value is the ESC's own float off
// the wire, so one that is not a number, or too large to be a current, is
// said as unreadable rather than formatted.
static const char* brakeAmpsText(float amps, char* out, size_t outSize) {
    if (!(amps > -100000.0f && amps < 100000.0f)) {  // NaN fails both
        snprintf(out, outSize, "unreadable");
        return out;
    }
    const long deciA = lroundf(amps * 10.0f);
    const long magnitude = deciA < 0 ? -deciA : deciA;
    snprintf(out, outSize, "%s%ld.%ld", deciA < 0 ? "-" : "", magnitude / 10, magnitude % 10);
    return out;
}

// Says when the feet start or stop being held at zero because an ESC has not
// answered (both feet or neither, include/vesc_uart_link.h), once per change.
// Integers and fixed words only: this runs on Core 1.
static void logBothAnswering() {
    if (g_link.state != VescUartLinkState::Driving || g_link.waitingForBoth == g_loggedWaiting) {
        return;
    }
    g_loggedWaiting = g_link.waitingForBoth;
    if (!g_loggedWaiting) {
        PA_LOG_INFO(TAG, "ESC 1 and ESC 2 answering - driving both feet");
        return;
    }
    const bool esc1 = g_link.esc[kVescEsc1].valuesFresh;
    const bool esc2 = g_link.esc[kVescEsc2].valuesFresh;
    PA_LOG_WARN(TAG, "%s not answered in %lu ms - both feet held at zero until both ESCs answer",
                (!esc1 && !esc2) ? "ESC 1 and ESC 2 have" : (!esc1 ? "ESC 1 has" : "ESC 2 has"),
                (unsigned long)kVescBothAnsweredWindowMs);
}

// Says what one ESC's app config means for a starved ESC, once, when the read
// settles (#536). Never written back: the setting is the builder's, in VESC
// Tool.
static void logAppconf(uint8_t i) {
    const VescUartEscReadback& esc = g_link.esc[i];
    if (esc.appconf == g_loggedAppconf[i]) {
        return;
    }
    g_loggedAppconf[i] = esc.appconf;
    const unsigned n = (unsigned)i + 1;
    char amps[16];
    switch (esc.appconf) {
        case VescAppconfVerdict::Ok:
            PA_LOG_INFO(TAG, "ESC %u brakes at %s A if the link stops for %lu ms", n,
                        brakeAmpsText(esc.timeout.timeoutBrakeCurrent, amps, sizeof(amps)),
                        (unsigned long)esc.timeout.timeoutMsec);
            break;
        case VescAppconfVerdict::Coasts:
            if (esc.timeout.timeoutMsec == 0) {
                PA_LOG_WARN(TAG,
                            "ESC %u has its timeout off - if the link stops it keeps the last duty;"
                            " set a timeout and a brake current in VESC Tool", n);
            } else {
                PA_LOG_WARN(TAG,
                            "ESC %u coasts if the link stops for %lu ms (brake current %s A) -"
                            " set a brake current in VESC Tool", n,
                            (unsigned long)esc.timeout.timeoutMsec,
                            brakeAmpsText(esc.timeout.timeoutBrakeCurrent, amps, sizeof(amps)));
            }
            break;
        case VescAppconfVerdict::Unreadable:
            PA_LOG_WARN(TAG, "ESC %u's settings could not be read - its timeout and brake current are unknown", n);
            break;
        case VescAppconfVerdict::NoAnswer:
            PA_LOG_WARN(TAG, "ESC %u did not send its app config - its timeout and brake current are unknown", n);
            break;
        case VescAppconfVerdict::Pending:
            break;  // only ever the starting state
    }
}

// Says when an ESC's kill switch or its own timeout comes on or goes off, from
// the status byte of its telemetry (kVescSelectiveDriveMask bit 21). In UART
// mode this is where the kill switch's state is shown (#542, #547).
static void logEscStatus(uint8_t i) {
    const VescUartEscReadback& esc = g_link.esc[i];
    if (!esc.valuesSeen) {
        return;
    }
    const unsigned n = (unsigned)i + 1;
    if (esc.values.killSwitchActive != g_loggedKill[i]) {
        g_loggedKill[i] = esc.values.killSwitchActive;
        if (g_loggedKill[i]) {
            PA_LOG_WARN(TAG, "ESC %u kill switch on - its motor is stopped", n);
        } else {
            PA_LOG_INFO(TAG, "ESC %u kill switch off", n);
        }
    }
    if (esc.values.timeoutActive != g_loggedEscTimeout[i]) {
        g_loggedEscTimeout[i] = esc.values.timeoutActive;
        if (g_loggedEscTimeout[i]) {
            PA_LOG_WARN(TAG, "ESC %u timed out - it got no duty within its timeout", n);
        } else {
            PA_LOG_INFO(TAG, "ESC %u timeout cleared - taking duty again", n);
        }
    }
}

// Opens the drive UART for ESC 1 and starts the link. ESC 2's id is the
// Setting's value now, at DriveTask's start, and not after: the Setting is
// staged at reboot like the member (ADR 0027). Nothing is written here; the
// first send() writes the first duty frame, and the ping when the id is to be
// found.
//
// The receive ring is 1024 B, not the core's 256 B default: an app-config
// reply is up to kVescMaxFrameLen (518 B), more than a 256 B ring holds, so a
// tick late enough while it arrives loses the tail and the read reports
// NoAnswer. 1024 B holds a whole reply and one tick's read
// (kVescUartLinkRxBytesPerTick) with room to spare. The core sets the size
// only before begin() (HardwareSerial::setRxBufferSize(), which refuses once
// the UART runs, arduino-esp32 3.3.13 HardwareSerial.cpp:672-677) and begin()
// allocates it once, in
// uart_driver_install(); this runs once, from DriveTask before its loop, never
// from the 50 Hz tick. The cost is 768 B more heap, only while this backend is
// bound.
static constexpr size_t kVescUartRxBufferBytes = 1024;
static_assert(kVescUartRxBufferBytes >= kVescMaxFrameLen + kVescUartLinkRxBytesPerTick,
              "the RX ring must hold a whole app-config reply and one tick's read");
static uint32_t flipskyVescUartBegin(HardwareSerial& uart) {
    if (uart.setRxBufferSize(kVescUartRxBufferBytes) != kVescUartRxBufferBytes) {
        PA_LOG_WARN(TAG, "drive UART receive buffer not set to %u B - a late tick may lose an app-config reply",
                    (unsigned)kVescUartRxBufferBytes);
    }
    uart.begin(kFlipskyVescUartDriveProfile.baud, SERIAL_8N1, PIN_DRIVE_RX, PIN_DRIVE_TX);
    const uint8_t esc2CanIdSetting = configCacheVescEsc2CanId();
    vescUartLinkBegin(&g_link, esc2CanIdSetting);
    __atomic_store_n(&g_linkStarted, true, __ATOMIC_RELEASE);
    g_loggedState = g_link.state;
    g_loggedTimeout = false;
    g_loggedEmptyReply = false;
    g_loggedWaiting = true;
    for (uint8_t i = 0; i < kVescEscCount; ++i) {
        g_loggedAppconf[i] = VescAppconfVerdict::Pending;
        g_loggedKill[i] = false;
        g_loggedEscTimeout[i] = false;
    }
    if (g_link.state == VescUartLinkState::Driving) {
        PA_LOG_INFO(TAG, "ESC 2 on CAN id %u, as set - both feet held at zero until both ESCs answer",
                    (unsigned)g_link.esc2CanId);
    } else {
        PA_LOG_INFO(TAG, "finding ESC 2 on CAN - ESC 1 held at zero and ESC 2 sent nothing until it answers");
    }
    return kFlipskyVescUartDriveProfile.baud;
}

// One duty frame to each ESC, every tick, a zero frame included: (0, 0)
// mixes to (0, 0) in every setting combination. The three Foot Mixer Settings
// and the live speedLimitMax are read here each tick, as the R/C PWM backend
// reads them, which is what makes them Immediate (#541); so is Maximum duty
// (#629), which the link scales both feet's duty by. ESC 1 is the left foot
// and ESC 2 the right; footSwap swaps them.
static void flipskyVescUartSend(HardwareSerial& uart, int16_t speed, int16_t steer) {
    FootMixSettings settings = {};
    int16_t speedLimitMax = 0;
    configCacheReadFootMix(&settings, &speedLimitMax);
    const FootMix feet = footMix(speed, steer, speedLimitMax, settings);
    const VescUartPort port = {&uart, uartPortWrite, uartPortRead};
    vescUartLinkTick(&g_link, port, millis(), feet.left, feet.right, configCacheVescMaxDutyPct());
    logLinkChange();
    logBothAnswering();
    for (uint8_t i = 0; i < kVescEscCount; ++i) {
        logAppconf(i);
        logEscStatus(i);
    }
}

// DriveTask calls this after send(), each tick. The UART is not read here:
// send() drains it, because the link's one request slot is shared with the
// duty frames and the tick is what times it. This only hands over a reading
// the link has completed, one from each ESC, in DriveFeedback's units, with
// the Foot Mixer Settings and the pole pairs read now so both are Immediate.
static bool flipskyVescUartPollFeedback(HardwareSerial& /*uart*/, DriveFeedback* out) {
    FootMixSettings settings = {};
    int16_t speedLimitMax = 0;
    configCacheReadFootMix(&settings, &speedLimitMax);
    return vescUartLinkTakeFeedback(&g_link, configCacheVescPolePairs(), settings, out);
}
#endif  // ARDUINO_ARCH_ESP32

const DriveBackend kFlipskyVescUartDriveBackend = {
    .profile = &kFlipskyVescUartDriveProfile,
    .currentReport = flipskyVescUartCurrentReport,
    .linkWord = flipskyVescUartLinkWord,
    .feetHeld = flipskyVescUartFeetHeld,
#ifdef ARDUINO_ARCH_ESP32
    .begin = flipskyVescUartBegin,
    .send = flipskyVescUartSend,
    .pollFeedback = flipskyVescUartPollFeedback,
#endif
};

#endif  // PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
