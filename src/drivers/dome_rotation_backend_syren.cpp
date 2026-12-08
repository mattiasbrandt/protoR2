// =============================================================================
// src/drivers/dome_rotation_backend_syren.cpp
//
// The SyRen 10 on packet serial (#572): the seam in
// include/dome_rotation_backend.h wired to the dome packet mailbox
// (include/dome_packet_mailbox.h, #577). The seam's dispatch
// (src/drivers/dome_rotation_backend.cpp) calls it when the bound row is the
// SyRen 10's.
//
// It never touches a wire. DriveTask owns the UART the Sabertooth and the
// SyRen share and is its one writer (#565); this backend leaves the dome's
// latest power in the mailbox, and the Sabertooth's send() carries it to
// address 129 as a third packet on every drive tick. The estop, Sleep Mode,
// the silence stop and the 30 s cap are settled in the Dome Rotation task
// before it calls in here, as for every backend.
//
// What domeSyrenWrite() returns is what reached the wire, never what was put:
// the Dome Bearing integrates it, and the reverse-follow wire and the dome's
// sent-share readout report it. With the Foot Drive switched off
// (enable_drive, AtReboot), the Sabertooth's send() never runs and DriveTask
// never reads the mailbox, so no power put here reaches the wire and the share
// returned is 0 (#584). DriveTask sends the SyRen its wake byte and a dome
// stop every tick instead, and nothing else (#586). The power still goes into
// the mailbox, the SyRen stays bound, and nothing falls back to another wire:
// the dome simply does not turn, and its readouts say so.
//
// With the Foot Drive on, the first kDomeWakeEarliestMs after boot are stops
// only (#598): until the wake byte has gone DriveTask turns every dome packet
// into a stop (include/dome_packet_mailbox.h). So a turn written then puts
// power 0 here as well as returning a share of 0, and domeSyrenHold() restates
// that 0: a one-shot turn asked in the first 2 s after boot does not run, and
// a stick resumes on its first resend after them. The put and the share follow
// one clock read, so they never disagree.
//
// The mailbox's contract, which this file holds to:
//   - the wake request goes up before the first put, so nothing but a stop
//     reaches a SyRen that has not yet heard its 0xAA (#598);
//   - the power is signed, -127..127, and the empty sentinel 0x8000 is never
//     put (a clamped power cannot be it);
//   - a power older than 100 ms is dropped for a stop, so the Dome Rotation
//     task restates the last one every tick (domeRotationBackendHold()).
//
// Linked only where the Sabertooth is (PA_CAP_DRIVE_BACKEND_SABERTOOTH): the
// mailbox is defined beside its one reader, the Sabertooth's backend, and
// without that reader nothing would carry the dome's packet. The whole file
// is under the gate rather than left out by the build's source filter, so a
// board that gains the gate gains this backend with it.
// =============================================================================

#include "dome_rotation_backend.h"

#if PA_CAP_DRIVE_BACKEND_SABERTOOTH

#include <Arduino.h>

#include "config_cache.h"
#include "dome_math.h"  // domeSpeedToPacket() - the mapping the Dome Bearing plans with
#include "dome_packet_mailbox.h"

// The row this file runs must describe it, as the RC pulse backend's asserts
// hold the ISDT ESC70's: its stop is a dome packet at power 0, it reports no
// pulse, its share is the packet mapping's, and it speaks the registry row's
// packet serial.
static_assert(kSyren10DomeRotationBackend.stop == DomeRotationStop::PowerZeroPacket,
              "the SyRen backend's stop is a dome packet at power 0");
static_assert(!kSyren10DomeRotationBackend.reportsPulse,
              "the SyRen backend puts no pulse on the wire, so it reports none");
static_assert(kSyren10DomeRotationBackend.shareMapping == DomeShareMapping::PacketPower,
              "the SyRen backend writes through domeSpeedToPacket(), so the Dome Bearing must"
              " plan with it");
static_assert(component_registry_detail::idEquals(kSyren10DomeRotationBackend.protocol,
                                                  "de_packet_serial"),
              "the SyRen 10's Dome Rotation row does not speak de_packet_serial: it is not this"
              " backend's");

// The last power put, restated by domeSyrenHold() every tick. Written and read
// by the Dome Rotation task alone (setup() before it starts).
static int16_t s_power = 0;

// Whether a dome packet can reach the wire this boot: the Foot Drive's
// enable_drive, read once in domeSyrenStart() as DriveTask reads it once at its
// start. Both reads see the same value: the Setting is AtReboot, and setup()
// runs domeRotationTaskInit() before the web server can store anything.
static bool s_driveOn = false;

// Whether kDomeWakeEarliestMs has passed since boot: domeWakeStep()'s own
// latch, set the first time a write with the Foot Drive on sees the time pass,
// as DriveTask's wakeSent is: once past, a millis() wrap 49.7 days later cannot
// bring the stops-only window back. Written and read by the Dome Rotation task
// alone.
static bool s_wakeTimePassed = false;

// The one path a power takes into the mailbox. The wake request goes up first,
// every time: domeRotationTaskInit() puts its stop before it runs the start-up
// rule, and a request is one atomic store that changes nothing after the
// first, so no put can ever precede it, whoever calls first.
static void putPower(int16_t power) {
    domePacketMailboxRequestWake(g_domePacketMailbox);
    s_power = power;
    domePacketMailboxPut(g_domePacketMailbox, power, millis());
}

void domeSyrenStart() {
    // The start-up rule is the wake request and nothing else. DriveTask holds
    // the 2 s after boot DE requires before the bauding character (spec sheet
    // 6.4), and sends only dome stops until the byte has gone (#598); nothing
    // here waits.
    // Beside it, the boot's one read of whether anything will carry a packet
    // (s_driveOn above); it puts nothing on the wire.
    domePacketMailboxRequestWake(g_domePacketMailbox);
    s_driveOn = configCacheDriveEnabled();
}

DomeRotationOutput domeSyrenWrite(float speed, uint8_t speedLimitPct) {
    // The SyRen's one mapping, shared with the Dome Bearing's turn plan
    // (domeSpeedToPacket(), include/dome_math.h, #600): the clamps, the
    // truncation toward zero and the share of the truncated power are all
    // there, so a turn the plan times is the turn this puts out.
    const DomePacketOutput out = domeSpeedToPacket(speed, speedLimitPct);
    // Before kDomeWakeEarliestMs DriveTask sends only stops (#598), so the turn
    // is not put: power 0 goes in instead, and the hold restates 0 rather than
    // carrying this power past the wake byte with a share of 0 reported for it.
    // DriveTask's own time rule, domeWakeStep(), read here on the same chip's
    // clock, so the two agree to within a tick (the wake tick itself carries
    // no dome packet). Its latch is this file's s_wakeTimePassed, never
    // DriveTask's wakeSent: once past, a millis() wrap cannot reopen the
    // window. With the Foot Drive off the real power is still put (#584):
    // nothing carries it either way, and the latch is left alone.
    const bool beforeWake =
        s_driveOn && domeWakeStep(s_wakeTimePassed, millis()) == DomeWakeStep::Stop;
    putPower(beforeWake ? (int16_t)0 : out.power);
    // What went out, not what was asked: the Dome Bearing integrates the share
    // the wire carries, truncation included. With the Foot Drive off nothing
    // carries the packet, so nothing went out (file header); before the wake
    // byte only a stop did.
    if (!s_driveOn || beforeWake) {
        return {0.0f, 0};
    }
    return {out.share, 0};
}

DomeRotationOutput domeSyrenStop() {
    putPower(0);
    return {0.0f, 0};
}

void domeSyrenHold() {
    putPower(s_power);
}

#endif  // PA_CAP_DRIVE_BACKEND_SABERTOOTH
