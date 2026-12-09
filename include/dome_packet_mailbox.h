// =============================================================================
// include/dome_packet_mailbox.h
//
// The dome packet mailbox (#577, decided in #565): how the dome's power reaches
// the drive wire when a Sabertooth is the Foot Drive and a SyRen turns the dome
// on the same one-way UART.
//
//   Dome Rotation task (Core 1)               DriveTask (Core 1, 50 Hz, owns UART1)
//     SyRen backend                             each tick, in the Sabertooth's send():
//       domePacketMailboxPut(power, now) --->     2 foot packets (address 128)
//       one slot, latest wins                     + 1 dome packet (address 129)
//                                                   from domePacketMailboxTake()
//
// DriveTask is the one writer on UART1 (#565): the dome task never touches the
// wire, it only leaves its latest power here, and DriveTask carries it.
//
// ONE SLOT, ONE WORD. The power and the low 16 bits of the writer's millis()
// are packed into one uint32_t and stored and loaded with one atomic each
// (the __atomic builtins src/drivers/drive_backend_flipsky_vesc_uart.cpp
// already uses), so a reader sees a whole put or the one before it, never half
// of one. One writer (the dome task), one reader (DriveTask): no lock, no
// queue, no heap. A put overwrites whatever was there.
//
// STALE AFTER 100 MS. A power older than kDomePacketStaleMs is not carried:
// DriveTask sends a dome stop instead, every tick, until a fresh put. That is
// five missed dome ticks. It is a backstop for a dome task that stops
// publishing, not the dome's safety story: the Latching Estop, Sleep and the
// 0.5 s silence stop all live in the Dome Rotation task above its seam
// (include/dome_rotation_backend.h, #504), and this mailbox carries only the
// power they produced. Nothing here reads the estop.
//
// THE AGE IS 16 BITS, AND THAT ALIASES. now16 - stamp16 is wrap-safe for a
// 100 ms check only while the writer keeps writing: a word left untouched
// reads as fresh again 65.536 s later. So the reader latches a word it has
// once judged stale, and holds it stale until the word changes. DriveTask
// takes every 20 ms, so it always sees a word go stale long before it could
// alias back.
//
// NOTHING PUBLISHED, NO DOME PACKET. The slot starts empty, a sentinel no put
// can produce, and while it is empty and no wake is pending DriveTask sends
// the feet only. That is the droid with no SyRen bound. A pending wake sends
// stops even from an empty slot (THE WAKE BYTE, below).
//
// THE WAKE BYTE (#562, amended #598). A SyRen 10 is a V1 driver: it autobauds
// on a lone 0xAA (spec sheet 6.4). The SyRen backend raises a one-shot
// request; DriveTask sends the byte once, no earlier than kDomeWakeEarliestMs
// after boot, alone on its tick. Nothing but stops goes before it: from
// DriveTask's first tick until the byte, every tick carries a dome packet at
// power 0, whatever the slot holds, so a Body Controller that restarts while
// the dome turns stops it at once rather than 2 s later (operator, 2026-12-08:
// "Stop it from boot"). A SyRen that has bauded already hears those stops; one
// still waiting for its 0xAA after a cold power-up is expected to ignore them,
// as it ignores the foot packets that go from the same first tick
// (unverified). The foot packets are never held. A request after the byte has
// gone is ignored: the byte is never repeated, because a V1 that has bauded
// cannot be re-bauded (spec sheet 6.4). Raise the request before the first
// put, or a put before it reaches the wire before the byte: a non-zero power
// to a SyRen whose byte is still pending. domeWakeStep() below is the one rule
// for this order; the Foot-Drive-off path (sabertoothSyrenStopsSend()) follows
// it too.
//
// Pure logic, header-only: no Arduino, no FreeRTOS, no heap, so the native
// build proves it and both tasks call it on their Core 1 real-time paths.
// =============================================================================
#pragma once

#include <stdint.h>

// A power older than this is not carried; DriveTask sends a dome stop (#577).
inline constexpr uint16_t kDomePacketStaleMs = 100;

// The SyRen's autobaud byte goes no earlier than this after boot: DE requires
// two seconds between power-up and the bauding character (spec sheet 6.4), and
// the SyRen powers with the droid.
inline constexpr uint32_t kDomeWakeEarliestMs = 2000;

// The dome's power on the wire's scale, -127..127 (include/de_packet.h,
// kDeFullScale). What a dome share means and how it maps here is the SyRen
// backend's (#572); the mailbox carries the signed power and clamps it.
inline constexpr int16_t kDomePacketPowerMax = 127;

// The empty slot: power field 0x8000 (INT16_MIN), which no clamped power can
// produce, so "never published" cannot be confused with "stop at ms 0".
inline constexpr uint32_t kDomePacketMailboxEmpty = 0x80000000u;

struct DomePacketMailbox {
    // High 16 bits: the power as int16_t. Low 16 bits: the writer's millis(),
    // truncated. Written by domePacketMailboxPut() alone, read by
    // domePacketMailboxTake() alone, each with one atomic access.
    uint32_t word = kDomePacketMailboxEmpty;
    // The one-shot wake request: raised by the writer, never cleared. Whether
    // the byte has gone is the reader's to remember (DomePacketReader), so the
    // reader never writes here.
    bool wakeRequested = false;
};

// The droid's one mailbox. Defined in src/drivers/drive_backend_sabertooth.cpp,
// so it links only into an image with PA_CAP_DRIVE_BACKEND_SABERTOOTH: the
// Sabertooth's send() is its one reader, and without it nothing would carry
// the dome's packet. The SyRen backend (#572) is its writer.
extern DomePacketMailbox g_domePacketMailbox;

// What DriveTask alone remembers between takes. Zero-initialised at begin().
struct DomePacketReader {
    bool wakeSent;        // the 0xAA byte has gone; it never goes again
    bool staleLatched;    // staleWord was judged stale and has not changed since
    uint32_t staleWord;
};

// One tick's dome decision, for the drive backend to encode.
struct DomePacketTick {
    bool sendWake;   // send the lone 0xAA this tick
    bool sendDome;   // send a dome packet this tick, carrying power
    int16_t power;   // -127..127; 0 when the slot is stale or the wake is pending
};

// Where a pending wake byte stands this tick (domeWakeStep()).
enum class DomeWakeStep : uint8_t {
    Stop,  // before kDomeWakeEarliestMs: a dome packet at power 0, nothing else
    Wake,  // the 0xAA goes this tick, alone
    Sent,  // the byte has gone: the dome is carried as usual
};

// -----------------------------------------------------------------------------
// domeWakeStep()
// The one order every path to the SyRen follows (#562, #598): dome stops until
// kDomeWakeEarliestMs, then the wake byte alone on one tick, then the dome.
// wakeSent is the caller's own memory of the byte; this sets it on the Wake
// tick, and from then on every call returns Sent.
// thread-safe: the caller's own state only; DriveTask calls it.
// -----------------------------------------------------------------------------
inline DomeWakeStep domeWakeStep(bool& wakeSent, uint32_t nowMs) {
    if (wakeSent) {
        return DomeWakeStep::Sent;
    }
    if (nowMs < kDomeWakeEarliestMs) {
        return DomeWakeStep::Stop;
    }
    wakeSent = true;
    return DomeWakeStep::Wake;
}

// -----------------------------------------------------------------------------
// domePacketMailboxPut()
// Leave the dome's latest power, clamped to -127..127, stamped with nowMs.
// Latest wins: the previous value is overwritten.
// thread-safe: the one writer (the Dome Rotation task) only.
// -----------------------------------------------------------------------------
inline void domePacketMailboxPut(DomePacketMailbox& mailbox, int16_t power, uint32_t nowMs) {
    if (power > kDomePacketPowerMax) {
        power = kDomePacketPowerMax;
    } else if (power < -kDomePacketPowerMax) {
        power = -kDomePacketPowerMax;
    }
    const uint32_t word = ((uint32_t)(uint16_t)power << 16) | (uint32_t)(uint16_t)nowMs;
    __atomic_store_n(&mailbox.word, word, __ATOMIC_RELEASE);
}

// -----------------------------------------------------------------------------
// domePacketMailboxRequestWake()
// Ask DriveTask for the SyRen's one 0xAA autobaud byte. Once per boot is
// enough; a later call changes nothing.
// thread-safe: the one writer (the Dome Rotation task) only.
// -----------------------------------------------------------------------------
inline void domePacketMailboxRequestWake(DomePacketMailbox& mailbox) {
    __atomic_store_n(&mailbox.wakeRequested, true, __ATOMIC_RELEASE);
}

// -----------------------------------------------------------------------------
// domePacketMailboxLoad()
// The slot's word, in one atomic load. Separate from the decision so a caller
// loads first and reads its clock second: the other order lets a put land
// between the two with a stamp newer than "now".
// thread-safe: the one reader (DriveTask) only.
// -----------------------------------------------------------------------------
inline uint32_t domePacketMailboxLoad(const DomePacketMailbox& mailbox) {
    return __atomic_load_n(&mailbox.word, __ATOMIC_ACQUIRE);
}

// -----------------------------------------------------------------------------
// domePacketMailboxTake()
// This tick's dome decision from a word loaded by domePacketMailboxLoad(), the
// reader's own state, and nowMs read AFTER that load:
//   - wake requested, not yet sent:  before kDomeWakeEarliestMs a dome stop
//                                    (power 0), whatever the slot holds, and
//                                    the slot and stale latch untouched; at
//                                    or after it the wake byte alone
//   - empty slot:                    no dome packet (feet only)
//   - age > kDomePacketStaleMs:      a dome stop (power 0)
//   - otherwise:                     the slot's power
// A stamp a little newer than nowMs (a put that landed after the caller's
// clock read) reads as fresh, age 0.
// thread-safe: the one reader (DriveTask) only.
// -----------------------------------------------------------------------------
inline DomePacketTick domePacketMailboxTake(const DomePacketMailbox& mailbox, uint32_t word,
                                            DomePacketReader& reader, uint32_t nowMs) {
    DomePacketTick tick = {false, false, 0};

    // Only a requested wake steps: with no SyRen bound the request never goes
    // up, and the feet-only wire stays as it was.
    if (!reader.wakeSent && __atomic_load_n(&mailbox.wakeRequested, __ATOMIC_ACQUIRE)) {
        if (domeWakeStep(reader.wakeSent, nowMs) == DomeWakeStep::Stop) {
            // Nothing but stops before the byte; the slot waits.
            tick.sendDome = true;
            return tick;
        }
        // The byte goes alone on its tick; the next tick carries the dome.
        tick.sendWake = true;
        return tick;
    }

    if (word == kDomePacketMailboxEmpty) {
        return tick;
    }
    tick.sendDome = true;

    if (reader.staleLatched && word == reader.staleWord) {
        return tick;  // still the word that went stale: a stop
    }
    reader.staleLatched = false;

    // Signed, so a stamp just ahead of nowMs is age <= 0 rather than ~65 s.
    const int16_t age = (int16_t)(uint16_t)((uint16_t)nowMs - (uint16_t)word);
    if (age > (int16_t)kDomePacketStaleMs) {
        reader.staleLatched = true;
        reader.staleWord = word;
        return tick;
    }
    tick.power = (int16_t)(uint16_t)(word >> 16);
    return tick;
}
