// =============================================================================
// src/drivers/drive_backend_sabertooth.cpp
//
// The Sabertooth Foot Drive backend in packet serial (#571): the seam in
// include/drive_backend.h wired to a Sabertooth 2x32 (or a 2x25 V2) at address
// 128 on the drive UART. Wire facts are
// docs/spec-sheets/sabertooth-syren-packet-serial.md; the frames come from
// include/de_packet.h. The DE Arduino library is reference only and none of
// its code is here.
//
// ONE WAY. Packet serial only transmits (spec sheet 8.1: "The host's receive
// line is not connected to the Sabertooth"), so begin() opens UART1 with the
// lane's TX pin alone and leaves the RX pin unclaimed (#559). The controller
// reports nothing, which the profile and the registry row both say (#568).
//
// THE TX PIN AT BOOT. A 2x25 V1 can autobaud on noise on its S1 line while the
// host boots (spec sheet 6.4, #562). On firebeetle2 the lane's TX is GPIO20,
// which has no boot-strapping role: docs/pin_map.md lists the board's
// strapping pins as GPIO 4, 5, 34, 35 and 36 ("GPIO Budget and Exposed Pin
// Constraints"). The S1 pull-down the spec sheet asks for (7.3) is wiring,
// not firmware.
//
// This translation unit is the only place in the drive path that knows the
// feet are a Sabertooth. DriveTask above it decides what to send and when; the
// cap, the failsafe zeroing, the latching estop and the 50 Hz zero frames are
// settled before it calls in here. What it adds below the seam is
// sabertoothFeetEncode() (include/sabertooth_feet.h), pure: the Foot Mixer,
// then one packet per foot.
//
// The whole file is gated: every env compiles all of src/, and an image
// without the Board Capability Gate links none of this.
// =============================================================================

#include "drive_backend.h"

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH

// The builder's choice of this member, and the Foot Mixer Settings this file
// reads every tick, are declared in src/config_settings.cpp only where the
// Flipsky Mini V6 MK5 is built. Without them the Sabertooth could not be
// picked, and Reverse and Swap could not be set: an image that turns this gate
// on alone must declare them for it first (artoo-esp32, #574).
#if !PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
  #error "the Foot Drive member and Foot Mixer Settings are declared only under PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC: declare them for the Sabertooth too"
#endif

#include "component_registry.h"
#include "config_cache.h"  // configCacheReadFootMix() -- the Foot Mixer Settings, every tick
#include "de_packet.h"
#include "foot_mixer.h"
#include "sabertooth_feet.h"

#ifdef ARDUINO_ARCH_ESP32
#include <HardwareSerial.h>
#endif

// The profile must describe this unit: packet serial, at the factory baud the
// droid never changes (#562), and nothing read back.
static_assert(component_registry_detail::idEquals(kSabertoothDriveProfile.protocol, "de_packet_serial"),
              "the Sabertooth row does not speak de_packet_serial: it is not this backend's");
static_assert(kSabertoothDriveProfile.baud == 9600,
              "the droid runs a Sabertooth at its factory 9600 baud and never sends command 15"
              " (#562); a builder-set baud is its own change (#578)");
static_assert(!kSabertoothDriveProfile.reportsFeedback,
              "packet serial is one-way: the Sabertooth row cannot declare feedback");
static_assert(kSabertoothFeetFrameLen <= DRIVE_BACKEND_FRAME_MAX_BYTES,
              "both feet's packets do not fit the catalogue's frame ceiling");
// Bus time (spec sheet 8.2): both packets, 10 bit-times a byte at 8N1, must
// leave the wire within one tick, or each tick's packets would queue behind the
// last one's and the feet would fall further behind the droid every tick.
// Stated in bit-times against the baud, so it needs no floating point:
// 80 bits * 1000 ms <= 20 ms * 9600 baud.
static_assert((uint32_t)kSabertoothFeetFrameLen * 10u * 1000u <=
                  (uint32_t)DRIVE_FRAME_PERIOD_MS * kSabertoothDriveProfile.baud,
              "both feet's packets take longer on the wire than one drive tick at this baud");

// Nothing is ever read back.
static DriveCurrentReport sabertoothCurrentReport() {
    return DriveCurrentReport::NotReported;
}

#ifdef ARDUINO_ARCH_ESP32
// The lane's RX pin, left to nobody: HardwareSerial::begin() keeps a negative
// pin unchanged, and on a UART opened for the first time that is no pin, so
// the RX pad is never attached (arduino-esp32 3.3.7, HardwareSerial.cpp and
// esp32-hal-uart.c _uartAttachPins()).
static constexpr int8_t kNoRxPin = -1;

// Opens the drive UART, TX only, and arms the controller's serial timeout:
// command 14, 200 ms, on every boot, because a 2x25 V2 forgets it at power-off
// (#563). Sent once, here, before the first motor packet. A controller powered
// after this boot never sees it and stays unarmed until the next one; the
// profile's Drifts is that case.
//
// The write cannot block the drive task: these 4 bytes and each tick's 8 go
// into an empty 128-byte hardware FIFO, and each tick's 8 leave it in 8.33 ms,
// well inside the 20 ms before the next.
static void sabertoothBegin(HardwareSerial& uart) {
    uart.begin(kSabertoothDriveProfile.baud, SERIAL_8N1, kNoRxPin, PIN_DRIVE_TX);
    uint8_t frame[kDeFrameLen];
    const size_t len = deEncodeSerialTimeout(frame, sizeof(frame), kDeAddressFeet);
    // Unreachable by construction, as in sabertoothSend(): the buffer is one
    // frame and the address is the feet's. Never a partial frame.
    if (len == 0) {
        return;
    }
    uart.write(frame, len);
}

// Two packets, every tick, a zero frame included: (0, 0) mixes to (0, 0) in
// every setting combination and leaves as a stop on motor 1 and motor 2. The
// three Foot Mixer Settings and the live speedLimitMax are read here each
// tick, which is what makes them Immediate (#541), exactly as the Flipsky Mini
// V6 MK5 backends read them.
static void sabertoothSend(HardwareSerial& uart, int16_t speed, int16_t steer) {
    FootMixSettings settings = {};
    int16_t speedLimitMax = 0;
    configCacheReadFootMix(&settings, &speedLimitMax);
    uint8_t frames[kSabertoothFeetFrameLen];
    const size_t len =
        sabertoothFeetEncode(frames, sizeof(frames), speed, steer, speedLimitMax, settings);
    // Unreachable by construction: the buffer holds both packets and the
    // address is the feet's. Kept as a hard guard rather than a partial write:
    // one foot's packet without the other's leaves that foot on last tick's
    // command while the next tick is 20 ms away.
    if (len == 0) {
        return;
    }
    uart.write(frames, len);
}

// The profile declares no feedback, so DriveTask never calls this; it is
// here because a row's pointers are never null.
static bool sabertoothPollFeedback(HardwareSerial& /*uart*/, DriveFeedback* /*out*/) {
    return false;
}
#endif  // ARDUINO_ARCH_ESP32

const DriveBackend kSabertoothDriveBackend = {
    .profile = &kSabertoothDriveProfile,
    .currentReport = sabertoothCurrentReport,
    .linkWord = nullptr,  // a one-way wire has no link state to report
#ifdef ARDUINO_ARCH_ESP32
    .begin = sabertoothBegin,
    .send = sabertoothSend,
    .pollFeedback = sabertoothPollFeedback,
#endif
};

#endif  // PA_CAP_DRIVE_BACKEND_SABERTOOTH
