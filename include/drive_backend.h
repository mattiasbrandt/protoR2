// =============================================================================
// include/drive_backend.h
//
// The Foot Drive backend seam (#339, from #304).
//
// WHERE THE LINE IS. Everything a drive command passes through before it gets
// here is generic and no backend can reach it:
//
//   - the DriveTask speed cap and the failsafe zeroing  (driveArbiterResolve())
//   - the latching estop                                (include/failsafe_gate.h)
//   - the 50 Hz zero-frame continuity guarantee         (the unconditional
//                                                        DriveBackend::send() in
//                                                        src/tasks/drive.cpp)
//
// Those three are AGENTS.md safety invariants. A seam that let any of them
// become a backend's choice would be the wrong seam, so what a backend gets is
// a value and a wire, and what it declares about itself is data.
//
// WHY THE SEAM EXISTS AT ALL. Every drive controller has some version of
// "keep talking to me", and they are not the same rule twice. A hoverboard's
// timeout is always on, and starving it keeps the wheels turning on the last
// command before the board acts: EFeru firmware holds it 800 ms and then
// coasts; RoboDurden firmware holds it 500 ms and then soft-brakes and
// releases the bridge. A packet-serial controller's (Sabertooth setTimeout(),
// 100 ms granularity, 100 ms minimum) is opt-in: only a 2x25 V2 or newer on
// which command 14 was sent since its last power-up stops when starved. A V1,
// or one that was never armed or has browned out since, holds its last
// command for as long as it is starved. Same class of rule, different windows
// and different ends, so it can never be one shared constant - and the
// generic emitter cannot pick a cadence without asking the backend. None of
// these far ends can be trusted to stop the wheels in time on its own, which
// is why zero-frame continuity sits above the seam and is unconditional.
//
// WHICH BACKEND RUNS is a runtime choice, not a build's (#543): every backend
// this image carries is linked, each as one DriveBackend row below, and the
// Foot Drive Component Member picks one at boot (include/drive_foot_member.h,
// ADR 0027, ADR 0042). Only the row DriveTask calls changes; the tick, the cap
// and the estop above it do not.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "component_registry.h"  // componentPartCapabilities() -- the row a profile reads
#include "config.h"
#include "drive_capabilities.h"   // DRIVE_CAP_* -- the Foot Drive family's vocabulary

#ifdef ARDUINO_ARCH_ESP32
class HardwareSerial;
#endif

// What the far end does when it stops being fed.
enum class DriveStarvation : uint8_t {
    Stops = 0,   // safe: the controller cuts its own motors
    Drifts = 1,  // hazard: the controller holds the last command it was given
};

// One catalogue row per drive backend, carrying its own wire settings.
// Adding a foot drive is adding a row: baud, the protocol spoken over it and
// the continuity deadline live here, never in DriveTask.
struct DriveBackendProfile {
    const char* id;                 // Component Member identifier
    const char* protocol;           // Component Protocol spoken on the wire
    uint32_t baud;
    uint16_t continuityDeadlineMs;  // longest gap allowed between frames to the far end;
                                    // can be shorter than the far end's own timeout
    DriveStarvation starvation;     // what that far end does once starved
    bool reportsFeedback;           // false -> pollFeedback() never reports
};

// Whether the Foot Drive with this Component Registry id reports readings
// back. Read from the row's own capability word rather than written into the
// profile, so the firmware's answer and the one GET /api/identity/components
// gives the browser are the same declaration and cannot drift apart (ADR 0042).
// The Flipsky Mini V6 MK5's VESC UART profile is the one row that does not
// read it, because its answer is the protocol's and not the product's; its
// static_assert below holds the two apart only while the word says 0 (#547).
constexpr bool driveBackendReportsFeedback(const char* registryId) {
    return (componentPartCapabilities(registryId) & DRIVE_CAP_REPORTS_FEEDBACK) != 0;
}

// Longest wire frame any backend in the catalogue emits. Sized here so the
// caller's buffer is a fixed stack allocation on the Core 1 real-time path.
// 12 since #544: a COMM_SET_DUTY forwarded to the second Flipsky Mini V6 MK5
// over CAN (include/vesc_uart_link.h); the hoverboard's frame is 8.
constexpr size_t DRIVE_BACKEND_FRAME_MAX_BYTES = 12;

// Drive telemetry a backend can report back. Not universal: a backend whose
// profile says reportsFeedback == false never fills one in.
struct DriveFeedback {
    int16_t batteryRaw;    // V x 100
    int16_t boardTempRaw;  // degC x 10
    int16_t speedR;        // right wheel, RPM
    int16_t speedL;        // left wheel, RPM
    int16_t currentL;      // left wheel current x 100 = A (0 where unreported)
    int16_t currentR;      // right wheel current x 100 = A (0 where unreported)
    // Each foot's ESC kill switch, where the far end reports one: the Flipsky
    // Mini V6 MK5 over VESC UART, from status bit 21 of its telemetry (#547),
    // put on a foot the way speed and current are. killReported false says
    // this backend has no kill switch to report, and killL/killR are false.
    // A caller zero-initialises the struct, so a backend that never sets them
    // reports none.
    bool killReported;
    bool killL;
    bool killR;
};

// Whether this backend's feedback frames carry a motor current. A frame that
// does not still fills DriveFeedback.currentL/R - with 0 - so a reader that
// needs to tell "no current drawn" from "no current reported" asks here.
enum class DriveCurrentReport : uint8_t {
    Unknown = 0,  // no feedback frame decoded since begin
    Reported,
    NotReported,
};

// -----------------------------------------------------------------------------
// DriveBackend -- one linked backend: its profile and the four calls DriveTask
// and the reaction readers make on it. A row is constant and lives in flash;
// which row runs is bound once in setup() (include/drive_foot_member.h).
// -----------------------------------------------------------------------------
struct DriveBackend {
    const DriveBackendProfile* profile;

    // currentReport()
    // thread-safe: any task. It reads decode state DriveTask owns without a
    // lock, and may: the answer is two flags, each a single byte the decoder
    // sets on the first good frame and then leaves. The worst a reader can see
    // is that one frame's answer half-written, for one read, and a current that
    // is not reported reads 0 either way. Nothing is added to DriveTask's loop
    // for it.
    DriveCurrentReport (*currentReport)();

    // linkWord()
    // The state of the backend's link to the Foot Drive as one word for
    // GET /api/status ("footDrive.link"), or nullptr for a backend that keeps
    // none, whose row leaves this member out, and from a backend whose link
    // has not started (the Foot Drive was switched off at boot). The VESC UART backend says
    // whether it is finding ESC 2, driving, holding both feet for an ESC that
    // has not answered, or refusing to drive, and why (#555); a status page
    // otherwise reads all of those as no answer.
    // thread-safe: any task, as currentReport(): it reads two bytes the drive
    // tick writes, without a lock. A reader between the two sees one tick's
    // word late, for one read.
    const char* (*linkWord)();

    // feetHeld()
    // Whether the backend's last send() held the feet at zero whatever it was
    // given, or nullptr for a backend that always sends what it is given,
    // whose row leaves this out. Only VESC UART holds them: while it finds
    // ESC 2, refuses to drive, or waits for both ESCs to answer
    // (vescUartLinkFeetHeld(), include/vesc_uart_link.h). DriveTask resets
    // the Drive Shaper on it, one tick after the send it reports on, so the
    // feet ramp from zero when the hold ends (#630). It raises no failsafe
    // layer and is not a stop now.
    // thread-safe: only from the task that owns the drive lane, after begin().
    bool (*feetHeld)();

#ifdef ARDUINO_ARCH_ESP32
    // begin()
    // Opens whatever the backend drives on the drive lane and resets whatever
    // decode state it keeps. Called once by DriveTask, before the first send. A
    // backend that programs a hardware timeout of its own does it here. A
    // backend that does not speak serial leaves `uart` closed: the lane's pins
    // are then its own. Returns the baud it opened `uart` at, 0 when it left it
    // closed: the profile's, or the builder's where a Setting overrides it (the
    // Sabertooth's, #578), so DriveTask's start line names the rate on the wire.
    uint32_t (*begin)(HardwareSerial& uart);

    // send()
    // Emit one command. Called every tick by DriveTask, including the zero
    // frames -- suppressing a frame is not a backend's decision to make.
    // thread-safe: must only be called from the task that owns the drive lane.
    void (*send)(HardwareSerial& uart, int16_t speed, int16_t steer);

    // pollFeedback()
    // Non-blocking; drains whatever the backend has to say and reports true
    // when a complete reading was decoded. Always false where the profile
    // declares no feedback, and DriveTask does not call it there.
    // thread-safe: must only be called from the task that owns the drive lane.
    bool (*pollFeedback)(HardwareSerial& uart, DriveFeedback* out);
#endif
};

// The generic tick is fixed and the backend declares what it needs; this is
// the guard that stops the two drifting apart. A backend that declares a
// deadline shorter than the emitter's tick is a build error, not a droid that
// misses its own deadline on the bench. Every linked profile is held to it,
// because any of them can be the one a droid boots on.
constexpr bool driveBackendFedInTime(const DriveBackendProfile& profile) {
    return DRIVE_FRAME_PERIOD_MS <= profile.continuityDeadlineMs;
}

#if !PA_CAP_DRIVE_BACKEND_HOVERBOARD && !PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC && \
    !PA_CAP_DRIVE_BACKEND_SABERTOOTH
  #error "no Board Capability Gate selects a drive backend: add a row and select it here"
#endif

#if PA_CAP_DRIVE_BACKEND_HOVERBOARD
// The hoverboard's Component Registry id, named once so the profile's id and
// the row its feedback bit is read from cannot be two different spellings.
inline constexpr char kHoverboardRegistryId[] = "hoverboard";
static_assert(componentPartExists(kHoverboardRegistryId),
              "the drive backend cites a product id no Component Registry row declares; a typo"
              " here would otherwise read as a Foot Drive that reports nothing");

// Hoverboard mainboard on EFeru FOC or RoboDurden Gen2.x (REMOTE_ROS2)
// firmware, 8-byte command frames over UART. The 20 ms deadline is the
// droid's, not the board's: starved, the board holds its last command for
// 800 ms (EFeru, then a coast) or 500 ms (RoboDurden, then a soft brake), so a
// frame every tick is what lets a zero command, an estop included, reach the
// wheels in one tick instead of after that window. Drifts is the honest class
// for both firmwares: the held window is motion nobody commanded. That is why
// zero-frame continuity is unconditional above this line.
inline constexpr DriveBackendProfile kHoverboardDriveProfile = {
    .id = kHoverboardRegistryId,
    .protocol = "hoverboard_gen2x",
    .baud = 115200,
    .continuityDeadlineMs = 20,
    .starvation = DriveStarvation::Drifts,
    .reportsFeedback = driveBackendReportsFeedback(kHoverboardRegistryId),
};
static_assert(driveBackendFedInTime(kHoverboardDriveProfile),
    "the generic drive tick is slower than the hoverboard's continuity deadline:"
    " raise DRIVE_FREQ_HZ or the backend cannot be fed in time");

// Defined in src/drivers/drive_backend_hoverboard.cpp.
extern const DriveBackend kHoverboardDriveBackend;

// -----------------------------------------------------------------------------
// hoverboardDriveEncode()
// Pure step: encode one resolved command into the hoverboard's wire frame.
// This is where the seam's (speed, steer) argument order meets the wire's
// (steer, speed), and it is separated from the write for exactly that reason --
// a transposition here swaps throttle and steering on a real droid, and it is
// invisible in a build.
// Returns the frame length, or 0 if bufSize cannot hold a whole frame. Never
// writes a partial frame.
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
size_t hoverboardDriveEncode(uint8_t* buf, size_t bufSize, int16_t speed, int16_t steer);
#endif  // PA_CAP_DRIVE_BACKEND_HOVERBOARD

#if PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC
// The Flipsky Mini V6 MK5's Component Registry id, named once for the same
// reason as the hoverboard's.
inline constexpr char kFlipskyVescRegistryId[] = "flipsky_vesc";
static_assert(componentPartExists(kFlipskyVescRegistryId),
              "the drive backend cites a product id no Component Registry row declares");

// Two Flipsky Mini V6 MK5 ESCs, one per foot, each fed a standard R/C servo
// pulse on one drive lane pin (src/drivers/drive_backend_flipsky_vesc_pwm.cpp,
// #543). No serial: the baud is 0 and the drive UART is never opened, so the
// lane's two pins are the pulses'. The ESC reports nothing back over a pulse
// (docs/spec-sheets/flipsky-vesc-foot-drive.md, "R/C PPM"), which the
// registry row's capability word already says.
//
// Starvation, from the spec sheet ("The motor timeout stops nothing", "R/C
// PPM"): when its pulses stop, the ESC holds the last command for its
// timeout_msec, 1000 ms by default, and then applies timeout_brake_current,
// 0.0 A by default - which releases the motor, so the droid coasts. Neither is
// protoR2's to set (#536). Drifts is the honest class, and the held second is
// why a pulse every tick, zero frames included, is what lets a zero command
// reach the feet in one tick.
//
// One thing the deadline does not cover, said here because it is not the
// UART backends' shape: LEDC repeats the last pulse on its own. If DriveTask
// itself stalls, the feet keep the last command it wrote, not a starved ESC's
// timeout, until the task watchdog resets the controller (WATCHDOG_TIMEOUT_S)
// and the pins go quiet. The TWDT bounds it; nothing on this side shortens it.
inline constexpr DriveBackendProfile kFlipskyVescPwmDriveProfile = {
    .id = kFlipskyVescRegistryId,
    .protocol = componentPartProtocol(kFlipskyVescRegistryId),
    .baud = 0,
    .continuityDeadlineMs = 20,
    .starvation = DriveStarvation::Drifts,
    .reportsFeedback = driveBackendReportsFeedback(kFlipskyVescRegistryId),
};
static_assert(driveBackendFedInTime(kFlipskyVescPwmDriveProfile),
    "the generic drive tick is slower than the Flipsky Mini V6 MK5's continuity deadline:"
    " raise DRIVE_FREQ_HZ or the backend cannot be fed in time");

// Defined in src/drivers/drive_backend_flipsky_vesc_pwm.cpp.
extern const DriveBackend kFlipskyVescPwmDriveBackend;

// The same two ESCs over VESC UART (src/drivers/drive_backend_flipsky_vesc_uart.cpp,
// #544): ESC 1 on the drive UART, ESC 2 behind it on a CAN cable, reached by
// COMM_FORWARD_CAN. The member is the same product as the row above; which of
// the two runs is the components.footDrive.protocol Setting, bound at boot
// (include/drive_foot_member.h). 115200 baud is the VESC's default UART rate
// (docs/spec-sheets/flipsky-vesc-foot-drive.md, "VESC UART"), and the builder
// sets the ESC's app to one that starts the UART there ("They are not freely
// combinable").
//
// Starvation is the R/C pulse's, from the same spec sheet ("The motor timeout
// stops nothing"): a VESC whose setpoints stop holds the last duty for
// timeout_msec, 1000 ms by default, then applies timeout_brake_current, 0 A by
// default, and the droid coasts. A forwarded setpoint resets ESC 2's timeout
// as well. Drifts, so a duty frame to each ESC every tick, zero frames
// included, is what lets a stop reach both feet in one tick.
//
// It reads both ESCs back (#547): their telemetry is this row's feedback, so
// it reports, where the same member over R/C PWM does not. The registry row's
// capability word is one per product and says 0, the R/C PWM answer, because
// a row carries one protocol (docs/products.yaml, flipsky_vesc: "the answer
// differs by protocol"). This row therefore declares its own answer instead
// of reading the word, and only while the word stays 0: the static_assert
// below fails the build the day a protocol-aware declaration sets it, so the
// two are then made one again rather than left to drift. The browser reads
// this profile's answer from the status frame's footDrive (#545), not the word.
inline constexpr DriveBackendProfile kFlipskyVescUartDriveProfile = {
    .id = kFlipskyVescRegistryId,
    .protocol = "vesc_uart",
    .baud = 115200,
    .continuityDeadlineMs = 20,
    .starvation = DriveStarvation::Drifts,
    .reportsFeedback = true,
};
static_assert(!driveBackendReportsFeedback(kFlipskyVescRegistryId),
              "the Flipsky Mini V6 MK5's capability word now declares feedback: read it here"
              " instead of declaring true, and keep the R/C PWM row reporting nothing");
static_assert(driveBackendFedInTime(kFlipskyVescUartDriveProfile),
    "the generic drive tick is slower than the Flipsky Mini V6 MK5's continuity deadline:"
    " raise DRIVE_FREQ_HZ or the backend cannot be fed in time");

// Defined in src/drivers/drive_backend_flipsky_vesc_uart.cpp.
extern const DriveBackend kFlipskyVescUartDriveBackend;
#endif  // PA_CAP_DRIVE_BACKEND_FLIPSKY_VESC

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH
// The Sabertooth 2x32's Component Registry id, named once for the same reason
// as the hoverboard's. A Sabertooth 2x25 V2 runs on the same row and driver: it
// takes the same 4-byte packets (docs/products.yaml, sabertooth_2x32).
inline constexpr char kSabertoothRegistryId[] = "sabertooth_2x32";
static_assert(componentPartExists(kSabertoothRegistryId),
              "the drive backend cites a product id no Component Registry row declares");

// A Sabertooth in packet serial, address 128, fed two independent-mode frames
// a tick on the drive UART's TX pin alone (src/drivers/drive_backend_sabertooth.cpp,
// #571). Wire facts: docs/spec-sheets/sabertooth-syren-packet-serial.md.
//
// Baud: 9600, the factory default of every Sabertooth this row covers (spec
// sheet 6.4, #562), and the default of the footDriveBaud Setting
// (include/sabertooth_baud.h, #578), which overrides it at boot: begin() opens
// the UART at the stored rate, for a builder whose Sabertooth was set to
// another one. The droid never sends command 15, so it never changes the
// controller's stored rate.
//
// Starvation (spec sheet 7.1, #563): begin() arms the controller's serial
// timeout at 200 ms with command 14 on every boot, and send() sends it again
// once a second (#577), and an armed 2x25 V2 cuts its motors when starved.
// Drifts is still the honest class. The timeout does not survive a controller
// power cycle or brownout, which the droid cannot see on a one-way wire, so
// one powered or browned out mid-run is unarmed for up to a second, until the
// next re-arm; a 2x25 V1 documents commands 0-13 only and may ignore command 14;
// whether a 2x32 takes it is expected, unverified. A controller left unarmed
// holds its last command for as long as it is starved, so a frame to each
// motor every tick, zero frames included, is what lets a stop reach the feet
// in one tick.
//
// The SyRen dome shares the wire (#565): the same send() carries the dome's
// packet from the dome packet mailbox (include/dome_packet_mailbox.h).
//
// Bus time: the worst tick is two foot frames, one dome frame and the re-arm,
// 16 bytes at 8N1, 160 bit-times, 16.7 ms at 9600 baud, inside the 20 ms tick
// (spec sheet 8.2). A static_assert in the backend holds it to the slowest
// rate the Setting offers, so a lower baud added to the list that cannot carry
// the worst tick is a build error.
//
// Nothing is read back: packet serial is one-way, and the registry row's
// capability word says so (#568).
inline constexpr DriveBackendProfile kSabertoothDriveProfile = {
    .id = kSabertoothRegistryId,
    .protocol = componentPartProtocol(kSabertoothRegistryId),
    .baud = 9600,
    .continuityDeadlineMs = 20,
    .starvation = DriveStarvation::Drifts,
    .reportsFeedback = driveBackendReportsFeedback(kSabertoothRegistryId),
};
static_assert(driveBackendFedInTime(kSabertoothDriveProfile),
    "the generic drive tick is slower than the Sabertooth's continuity deadline:"
    " raise DRIVE_FREQ_HZ or the backend cannot be fed in time");

// Defined in src/drivers/drive_backend_sabertooth.cpp.
extern const DriveBackend kSabertoothDriveBackend;

#ifdef ARDUINO_ARCH_ESP32
// The SyRen 10's stops with the Foot Drive switched off (#586). A SyRen on
// packet serial has no serial timeout and holds its last command until it
// hears another, so with the SyRen bound DriveTask's disabled path keeps
// telling it to stop: never a foot packet, never command 14, and never the
// dome packet mailbox, because with the Foot Drive off the dome does not turn
// (#584). Not a DriveBackend row: nothing here drives the feet.
//
// sabertoothSyrenStopsBegin()
// Opens the drive UART as sabertoothBegin() does, TX only at the footDriveBaud
// Setting's rate, and writes nothing. Returns the rate opened.
// thread-safe: DriveTask only, once, before the first sabertoothSyrenStopsSend().
uint32_t sabertoothSyrenStopsBegin(HardwareSerial& uart);

// sabertoothSyrenStopsSend()
// One drive tick: a dome packet at power 0 before kDomeWakeEarliestMs after
// boot, then the SyRen's 0xAA wake byte alone on one tick, then a dome packet
// at power 0 on every tick after (domeWakeStep(), include/dome_packet_mailbox.h).
// At most 4 bytes, into the empty hardware FIFO: it never waits.
// thread-safe: DriveTask only.
void sabertoothSyrenStopsSend(HardwareSerial& uart);
#endif
#endif  // PA_CAP_DRIVE_BACKEND_SABERTOOTH
