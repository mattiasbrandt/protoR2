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
// host boots (spec sheet 6.4, #562). The lane's TX has no boot-strapping role
// on either board. On firebeetle2 it is GPIO20; the ESP32-P4's strapping pins
// are GPIO34-GPIO38 (docs/spec-sheets/firebeetle2-esp32-p4-spec-sheet.md,
// "Strapping and Boot Behaviour"). On artoo-esp32 it is GPIO16; the classic
// ESP32's are GPIO0, GPIO2, MTDI (GPIO12), MTDO (GPIO15) and GPIO5 (ESP32
// Series Datasheet v5.3, section 3 "Boot Configurations"). The S1 pull-down
// the spec sheet asks for (7.3) is wiring, not firmware.
//
// This translation unit is the only place in the drive path that knows the
// feet are a Sabertooth. DriveTask above it decides what to send and when; the
// cap, the failsafe zeroing, the latching estop and the 50 Hz zero frames are
// settled before it calls in here. What it adds below the seam is
// sabertoothFeetEncode() (include/sabertooth_feet.h), pure: the Foot Mixer,
// then one packet per foot.
//
// THE DOME RIDES THIS WIRE (#565, #577). A SyRen at address 129 shares the
// TX line, and DriveTask is its one writer too: each tick, after the feet,
// send() appends the dome packet the Dome Rotation task left in the dome
// packet mailbox (include/dome_packet_mailbox.h), a stop once that is older
// than 100 ms, and nothing while it has never been filled. The SyRen's one
// 0xAA autobaud byte goes the same way, and until it has gone the dome packet
// is a stop from DriveTask's first tick (#598). Every dome decision, estop and
// Sleep included, is made above the dome's seam; this file only carries it.
//
// WITH THE FOOT DRIVE OFF (#586). The SyRen has no serial timeout and holds
// its last command, so with the SyRen bound DriveTask's disabled path opens
// this wire too, through sabertoothSyrenStopsBegin() and
// sabertoothSyrenStopsSend(): dome stops, the wake byte alone on its tick, then
// a dome stop every tick, and nothing else. No foot packet, no command 14, no
// mailbox.
//
// The whole file is gated: every env compiles all of src/, and an image
// without the Board Capability Gate links none of this.
// =============================================================================

#include "drive_backend.h"

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH

// The wire half -- begin(), send(), pollFeedback() and the UART they drive --
// is the firmware's alone. Decided here, where only drive_backend.h has been
// read, and so by what that header saw when it declared the DriveBackend row.
// On the native build config_cache.h below reaches the Arduino.h stub (through
// Preferences.h), which defines ARDUINO_ARCH_ESP32 too: an #ifdef further down
// would build the wire half against a row declared without those members.
#if defined(ARDUINO_ARCH_ESP32)
#define PA_SABERTOOTH_WIRE 1
#else
#define PA_SABERTOOTH_WIRE 0
#endif

#include "component_registry.h"
#include "config_cache.h"  // configCacheReadFootMix() -- the Foot Mixer Settings, every tick;
                           // configCacheSabertoothBaud() -- the baud, once per UART open
#include "de_packet.h"
#include "dome_packet_mailbox.h"
#include "foot_mixer.h"
#include "sabertooth_baud.h"
#include "sabertooth_feet.h"

#if PA_SABERTOOTH_WIRE
#include <Arduino.h>  // millis()
#include <HardwareSerial.h>
#include "soc/soc_caps.h"  // SOC_UART_FIFO_LEN
#endif

// The profile must describe this unit: packet serial, at the factory baud,
// which is the footDriveBaud Setting's default (#578), and nothing read back.
// The Setting picks the rate begin() opens at; the droid never sends command
// 15, so it never changes the controller's own (#562).
static_assert(component_registry_detail::idEquals(kSabertoothDriveProfile.protocol, "de_packet_serial"),
              "the Sabertooth row does not speak de_packet_serial: it is not this backend's");
static_assert(kSabertoothDriveProfile.baud == kSabertoothBauds[kSabertoothBaudDefault],
              "the Sabertooth row's baud is not the footDriveBaud Setting's default (#578)");
static_assert(!kSabertoothDriveProfile.reportsFeedback,
              "packet serial is one-way: the Sabertooth row cannot declare feedback");
static_assert(kSabertoothFeetFrameLen <= DRIVE_BACKEND_FRAME_MAX_BYTES,
              "both feet's packets do not fit the catalogue's frame ceiling");

// Command 14 again, once a second, besides begin()'s (#577): a Sabertooth
// still starting up when begin() ran, or one that browned out since, has lost
// its timeout, and on a one-way wire the droid cannot tell (spec sheet 7.1,
// caution 1). To the Sabertooth only, never the SyRen (#563).
static constexpr uint32_t kSabertoothRearmTicks = DRIVE_FREQ_HZ;

// What one tick can put on the wire. Every tick: both feet. Then at most one
// of the dome packet and the SyRen's wake byte (the wake goes alone, and a stop
// stands in for the dome before it, include/dome_packet_mailbox.h), and every
// kSabertoothRearmTicks-th tick command 14. The worst tick is feet + dome +
// timeout, 16 B.
static constexpr size_t kSabertoothDomeLen =
    (kDeFrameLen > kDeWakeLen) ? kDeFrameLen : kDeWakeLen;
static constexpr size_t kSabertoothWorstTickLen =
    kSabertoothFeetFrameLen + kSabertoothDomeLen + kDeFrameLen;
static_assert(kSabertoothWorstTickLen == 16,
              "the worst tick is 2 foot + 1 dome + 1 timeout packet (#577): if one of them"
              " changed size, recheck the bus time and the FIFO below");
// Bus time (spec sheet 8.2): the worst tick, 10 bit-times a byte at 8N1, must
// leave the wire within one tick, or each tick's packets would queue behind the
// last one's and the feet would fall further behind the droid every tick.
// The rate is the builder's (#578), so this holds for the slowest one the
// footDriveBaud Setting offers; every faster one leaves more of the tick.
// Stated in bit-times against the baud, so it needs no floating point:
// 160 bits * 1000 ms <= 20 ms * 9600 baud (16.7 ms of 20).
static_assert((uint32_t)kSabertoothWorstTickLen * 10u * 1000u <=
                  (uint32_t)DRIVE_FRAME_PERIOD_MS * sabertoothBaudSlowest(),
              "the worst tick's packets take longer on the wire than one drive tick at the slowest"
              " baud the footDriveBaud Setting offers");

// The droid's one dome packet mailbox (include/dome_packet_mailbox.h). Here
// because send() below is its one reader; the SyRen backend (#572) writes it.
DomePacketMailbox g_domePacketMailbox;

// Nothing is ever read back.
static DriveCurrentReport sabertoothCurrentReport() {
    return DriveCurrentReport::NotReported;
}

#if PA_SABERTOOTH_WIRE
// The lane's RX pin, left to nobody: HardwareSerial::begin() keeps a negative
// pin unchanged, and on a UART opened for the first time that is no pin, so
// the RX pad is never attached (arduino-esp32 3.3.7, HardwareSerial.cpp and
// esp32-hal-uart.c _uartAttachPins()).
static constexpr int8_t kNoRxPin = -1;

// The write cannot block the drive task. begin() gives the UART no TX
// buffer, so a write goes straight to the hardware FIFO and returns once the
// bytes are in it. The worst tick's 16 fit it, and they leave it in 16.7 ms at
// the slowest baud offered, inside the 20 ms before the next tick, so each
// tick finds it empty. Nothing here calls flush(), which would wait for the
// wire.
static_assert(kSabertoothWorstTickLen <= SOC_UART_FIFO_LEN,
              "the worst tick does not fit the UART's hardware FIFO: the drive task would"
              " wait on the wire");

// Reader state for the dome packet mailbox, and the ticks since command 14
// last went. DriveTask's alone: begin() and send() are only called from it.
static DomePacketReader s_domeReader = {};
static uint32_t s_ticksSinceArm = 0;

// Opens the drive UART TX only, at the footDriveBaud Setting's rate (#578),
// read once per open, so a saved rate takes effect at the next boot. The one
// open both paths share: the Foot Drive's begin() below, and the SyRen's
// stops-only lane with the Foot Drive off (sabertoothSyrenStopsBegin()).
// Returns the rate opened.
// always_inline, deliberately: sabertoothBegin() -> HardwareSerial::begin() is
// DriveTask's deepest route on the ESP32-P4 (tools/task_stack_recipes.json),
// and a frame of its own here would lengthen that chain by 16 B for a rule
// that is only spelled once.
static inline __attribute__((always_inline)) uint32_t openTxOnlyAtStoredBaud(
    HardwareSerial& uart) {
    const uint32_t baud = configCacheSabertoothBaud();
    uart.begin(baud, SERIAL_8N1, kNoRxPin, PIN_DRIVE_TX);
    return baud;
}

// Opens the drive UART, TX only, at the footDriveBaud Setting's rate
// (openTxOnlyAtStoredBaud()). Then arms
// the controller's serial timeout: command 14, 200 ms, on every boot, because
// a 2x25 V2 forgets it at power-off (#563). Sent here before the first motor
// packet, then again once a second from send(), so a controller powered after
// this boot is armed within a second of its first packet (#577). Whether it
// acts on command 14 at all is the profile's Drifts. Returns the rate opened.
static uint32_t sabertoothBegin(HardwareSerial& uart) {
    s_domeReader = {};
    s_ticksSinceArm = 0;
    const uint32_t baud = openTxOnlyAtStoredBaud(uart);
    uint8_t frame[kDeFrameLen];
    const size_t len = deEncodeSerialTimeout(frame, sizeof(frame), kDeAddressFeet);
    // Unreachable by construction, as in sabertoothSend(): the buffer is one
    // frame and the address is the feet's. Never a partial frame.
    if (len != 0) {
        uart.write(frame, len);
    }
    return baud;
}

// Two foot packets, every tick, a zero frame included: (0, 0) mixes to (0, 0)
// in every setting combination and leaves as a stop on motor 1 and motor 2.
// The three Foot Mixer Settings and the live speedLimitMax are read here each
// tick, which is what makes them Immediate (#541), exactly as the Flipsky Mini
// V6 MK5 backends read them.
//
// After the feet, in one write: command 14 to the Sabertooth on every
// kSabertoothRearmTicks-th tick, then the dome's packet to the SyRen, or its
// wake byte, from the dome packet mailbox. Until the wake byte has gone that
// dome packet is a stop, published or not (#598). The dome goes every tick
// once it has been published, a held power included, because a controller fed
// only on change starves its watchdog (#577). The extras are appended after
// the feet and an encoder refusal drops only that extra, so nothing on the
// dome's side can hold a foot packet back.
static void sabertoothSend(HardwareSerial& uart, int16_t speed, int16_t steer) {
    FootMixSettings settings = {};
    int16_t speedLimitMax = 0;
    configCacheReadFootMix(&settings, &speedLimitMax);
    uint8_t frames[kSabertoothWorstTickLen];
    size_t len =
        sabertoothFeetEncode(frames, kSabertoothFeetFrameLen, speed, steer, speedLimitMax, settings);
    // Unreachable by construction: the buffer holds both packets and the
    // address is the feet's. Kept as a hard guard rather than a partial write:
    // one foot's packet without the other's leaves that foot on last tick's
    // command while the next tick is 20 ms away.
    if (len == 0) {
        return;
    }

    // Every encoder below writes a whole frame or nothing (include/de_packet.h),
    // so a refusal adds 0 bytes and never part of a packet.
    if (++s_ticksSinceArm >= kSabertoothRearmTicks) {
        s_ticksSinceArm = 0;
        len += deEncodeSerialTimeout(frames + len, sizeof(frames) - len, kDeAddressFeet);
    }

    // Load first, clock second, so the stamp loaded is never newer than the
    // clock it is aged against. The other order lets a put land between the
    // two, and the take would see a stamp from after its own "now".
    const uint32_t domeWord = domePacketMailboxLoad(g_domePacketMailbox);
    const DomePacketTick dome =
        domePacketMailboxTake(g_domePacketMailbox, domeWord, s_domeReader, millis());
    if (dome.sendWake) {
        // Last in the tick, so the next byte on the wire is the next tick's
        // address 128, which opens a frame.
        len += deEncodeWake(frames + len, sizeof(frames) - len);
    } else if (dome.sendDome) {
        len += deEncodeMotor(frames + len, sizeof(frames) - len, kDeAddressDome, DeMotor::One,
                             dome.power);
    }
    uart.write(frames, len);
}

// Whether the stops-only path below has sent the SyRen's wake byte. Its own,
// not s_domeReader's: that path never reads the mailbox. DriveTask's alone.
static bool s_syrenStopsWakeSent = false;

uint32_t sabertoothSyrenStopsBegin(HardwareSerial& uart) {
    s_syrenStopsWakeSent = false;
    return openTxOnlyAtStoredBaud(uart);
}

// The mailbox's rule, through its own domeWakeStep() (include/dome_packet_mailbox.h),
// so the two paths cannot drift: a dome stop from the first tick, the wake byte
// alone on its tick no earlier than kDomeWakeEarliestMs after boot, once, then
// a stop on every tick after. One frame at most per tick, which the FIFO and
// the slowest baud carry far inside the tick (the worst tick's asserts above
// cover 16 bytes).
void sabertoothSyrenStopsSend(HardwareSerial& uart) {
    uint8_t frame[kSabertoothDomeLen];
    size_t len = 0;
    if (domeWakeStep(s_syrenStopsWakeSent, millis()) == DomeWakeStep::Wake) {
        len = deEncodeWake(frame, sizeof(frame));
    } else {
        // Before the byte and after it alike: power 0.
        len = deEncodeMotor(frame, sizeof(frame), kDeAddressDome, DeMotor::One, 0);
    }
    // Every encoder writes a whole frame or nothing (include/de_packet.h); a
    // refusal is unreachable by construction here, and sends nothing.
    if (len != 0) {
        uart.write(frame, len);
    }
}

// The profile declares no feedback, so DriveTask never calls this; it is
// here because a row's pointers are never null.
static bool sabertoothPollFeedback(HardwareSerial& /*uart*/, DriveFeedback* /*out*/) {
    return false;
}
#endif  // PA_SABERTOOTH_WIRE

const DriveBackend kSabertoothDriveBackend = {
    .profile = &kSabertoothDriveProfile,
    .currentReport = sabertoothCurrentReport,
    .linkWord = nullptr,  // a one-way wire has no link state to report
    .feetHeld = nullptr,  // every packet carries what it is given
#if PA_SABERTOOTH_WIRE
    .begin = sabertoothBegin,
    .send = sabertoothSend,
    .pollFeedback = sabertoothPollFeedback,
#endif
};

#endif  // PA_CAP_DRIVE_BACKEND_SABERTOOTH
