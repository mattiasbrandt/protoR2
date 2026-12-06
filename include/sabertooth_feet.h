// =============================================================================
// include/sabertooth_feet.h
//
// One drive tick for a Sabertooth Foot Drive as bytes on the wire (#571): the
// Foot Mixer (include/foot_mixer.h) splits the resolved (speed, steer) into one
// command per foot, and each foot leaves as one independent-mode packet to
// address 128 (include/de_packet.h, #564). Pure logic, header-only: no
// hardware, no FreeRTOS, no heap, so the drive backend calls it on the Core 1
// real-time path every tick, and the native build can prove the bytes without
// the backend that calls it (which only firebeetle2 compiles today).
//
// WHICH FOOT IS WHICH MOTOR. The left foot is motor 1 (commands 0/1) and the
// right foot motor 2 (commands 4/5). That is the order every Foot Drive
// already gives the Foot Mixer's two outputs: the Flipsky Mini V6 MK5's ESC 1
// is the left foot over VESC UART (include/vesc_uart_link.h), and its left
// pulse is on the lane's first pin over R/C PWM. Nothing in the controller
// makes either choice right; a droid wired the other way sets the builder's
// Swap rather than rewiring (#564).
//
// Independent mode only. Commands 8-11 (mixed mode) are not expressible through
// include/de_packet.h, and switching between the two modes stops the motors
// until both mixed values are re-sent (spec sheet 6.3).
//
// The cap is never this file's: the arbiter has clamped speed and steer, and
// footMix() holds each foot to speedLimitMax and that to SPEED_LIMIT_MAX, so at
// the default cap of 600 no packet carries a power past 76 of 127.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "de_packet.h"
#include "foot_mixer.h"

// Both feet's packets for one tick: motor 1 then motor 2.
inline constexpr size_t kSabertoothFeetFrameLen = 2 * kDeFrameLen;

// -----------------------------------------------------------------------------
// sabertoothFeetEncode()
// footMix(speed, steer, speedLimitMax, settings), then the left foot as a
// motor 1 packet and the right foot as a motor 2 packet, both to
// kDeAddressFeet. A zero frame, (0, 0), is two stop packets in every setting
// combination.
// Returns kSabertoothFeetFrameLen, or 0 if buf is null or bufSize cannot hold
// both packets. A caller sends nothing on 0, never part of buf: one foot's
// packet without the other's would leave a foot on last tick's command.
// thread-safe: yes (pure function)
// -----------------------------------------------------------------------------
inline size_t sabertoothFeetEncode(uint8_t* buf, size_t bufSize, int16_t speed, int16_t steer,
                                   int16_t speedLimitMax, const FootMixSettings& settings) {
    if (buf == nullptr || bufSize < kSabertoothFeetFrameLen) {
        return 0;
    }
    const FootMix feet = footMix(speed, steer, speedLimitMax, settings);
    // Neither can fail: the buffer holds both packets and the address is in
    // range. Checked anyway, so a future encoder refusal is a missing tick
    // rather than one foot's packet without the other's.
    const size_t left = deEncodeFootMotor(buf, kDeFrameLen, kDeAddressFeet, DeMotor::One, feet.left);
    const size_t right = deEncodeFootMotor(buf + kDeFrameLen, kDeFrameLen, kDeAddressFeet,
                                           DeMotor::Two, feet.right);
    if (left != kDeFrameLen || right != kDeFrameLen) {
        return 0;
    }
    return kSabertoothFeetFrameLen;
}
