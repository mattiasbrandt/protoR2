// =============================================================================
// include/marcduino_helpers.h
//
// Pure-math helpers for Marcduino command parsing.
// No Arduino, no FreeRTOS, no queues  --  safe to include in native unit tests.
//
// Extracted from src/drivers/dome_rx_parser.cpp so the mapping and conversion
// logic can be exercised without hardware dependencies.
// =============================================================================
#pragma once

#include <stddef.h>  // size_t
#include <stdint.h>
#include <stdlib.h>  // atoi
#include <string.h>  // strcmp, strlen, strncmp

#include "dome_link_lines.h"  // domeLinkHeadIs(), the link lines' heads
#include "ledc_pwm.h"       // SERVO_PULSE_MIN_US, SERVO_PULSE_MAX_US
#include "servo_backend.h"  // boardOutputAddress() - a panel number is a board Output

// -----------------------------------------------------------------------------
// marcduino_panel_to_arm_id()
// Map Marcduino panel number to internal armId.
//
//   Panel 1 -> armId 0  (ARM1)
//   Panel 2 -> armId 1  (ARM2)
//   Panel 3 -> armId 2  (AUX1)
//   Panel 4 -> armId 3  (AUX2)
//   Panel 5 -> armId 4  (AUX3)
//   Panel 0 or 99 -> armId 255  (broadcast  --  ARM1+ARM2)
//   Any other value -> 254  (invalid sentinel)
//
// Returns 254 for invalid panel numbers (caller must reject the command).
// Returns 255 for broadcast (panel 0 or 99).
// -----------------------------------------------------------------------------
inline uint8_t marcduino_panel_to_arm_id(int panel) {
    switch (panel) {
        case 1:
            return 0;
        case 2:
            return 1;
        case 3:
            return 2;
        case 4:
            return 3;
        case 5:
            return 4;
        case 0:
        case 99:
            return 255;  // broadcast
        default:
            return 254;  // invalid
    }
}

// -----------------------------------------------------------------------------
// marcduino_panel_to_arm_id_mv()
// Variant for :MV (position) commands  --  broadcast (0/99) is not valid for MV.
//
//   Panel 1-5 -> armId 0-4 (same as above)
//   Any other value -> 254 (invalid sentinel)
// -----------------------------------------------------------------------------
inline uint8_t marcduino_panel_to_arm_id_mv(int panel) {
    switch (panel) {
        case 1:
            return 0;
        case 2:
            return 1;
        case 3:
            return 2;
        case 4:
            return 3;
        case 5:
            return 4;
        default:
            return 254;  // invalid (includes 0 and 99  --  no broadcast for MV)
    }
}

// -----------------------------------------------------------------------------
// marcduino_is_panel_command()
// Whether a line has one of the four panel-family heads: :OP, :CL, :OF, :MV.
// -----------------------------------------------------------------------------
inline bool marcduino_is_panel_command(const char* line) {
    return line != nullptr && line[0] == ':' &&
           (strncmp(line, ":OP", 3) == 0 || strncmp(line, ":CL", 3) == 0 ||
            strncmp(line, ":OF", 3) == 0 || strncmp(line, ":MV", 3) == 0);
}

// True when every character of s is a decimal digit and there are at least
// `minDigits` of them.
inline bool marcduino_all_digits(const char* s, size_t minDigits) {
    size_t n = 0;
    for (; s[n] != '\0'; ++n) {
        if (s[n] < '0' || s[n] > '9') {
            return false;
        }
    }
    return n >= minDigits;
}

// -----------------------------------------------------------------------------
// marcduino_panel_command_well_formed()
// Whether a panel-family line carries a number made of digits and nothing
// else: :OPnn/:CLnn/:OFnn take two or more digits, :MVnn takes two digits and
// a value of one or more. atoi() reads anything else as 0, and 0 is the
// ARM1+ARM2 broadcast, so ":OPxx" used to open both arms (#449). A line with a
// panel head that fails this is malformed: the body refuses it and it is not
// forwarded (include/marcduino_ownership.h).
// -----------------------------------------------------------------------------
inline bool marcduino_panel_command_well_formed(const char* line) {
    if (!marcduino_is_panel_command(line)) {
        return false;
    }
    if (strncmp(line, ":MV", 3) == 0) {
        return strlen(line) >= 6 && marcduino_all_digits(line + 3, 3);
    }
    return marcduino_all_digits(line + 3, 2);
}

// -----------------------------------------------------------------------------
// marcduino_panel_command_arm_id()
// The Output a well-formed panel-family line (:OPnn, :CLnn, :OFnn, :MVnn...)
// names, read the one way both the body handler and the ownership resolver
// read it (include/marcduino_ownership.h). Two readings of one number is how a
// line the resolver calls the body's could reach a handler that refuses it.
//
//   :OP/:CL/:OF  the digits after the head, via marcduino_panel_to_arm_id()
//                (1-5, and 0/99 broadcast)
//   :MV          the two digits after the head, via
//                marcduino_panel_to_arm_id_mv() (1-5, no broadcast)
//
// Returns 254 for a line marcduino_panel_command_well_formed() refuses, or a
// number no Output answers to.
// -----------------------------------------------------------------------------
inline uint8_t marcduino_panel_command_arm_id(const char* line) {
    if (!marcduino_panel_command_well_formed(line)) {
        return 254;
    }
    if (strncmp(line, ":MV", 3) == 0) {
        return marcduino_panel_to_arm_id_mv(((line[3] - '0') * 10) + (line[4] - '0'));
    }
    return marcduino_panel_to_arm_id(atoi(line + 3));
}

// -----------------------------------------------------------------------------
// marcduino_panel_command_output()
// The same reading as marcduino_panel_command_arm_id(), as the Output Address
// the servo path names an Output by (#444). Panels 1-5 are the board's own
// Outputs, in its table's order, so the number becomes the address through
// the board's one mapping (include/servo_backend.h boardOutputAddress()).
//
// SERVO_OUTPUT_BOTH_ARMS for the 0/99 broadcast; SERVO_OUTPUT_NONE for a line
// marcduino_panel_command_arm_id() answers 254 for.
// -----------------------------------------------------------------------------
inline ServoOutputAddress marcduino_panel_command_output(const char* line) {
    const uint8_t index = marcduino_panel_command_arm_id(line);
    if (index == 255) {
        return SERVO_OUTPUT_BOTH_ARMS;
    }
    return boardOutputAddress(index);  // 254 is past the table: SERVO_OUTPUT_NONE
}

// -----------------------------------------------------------------------------
// marcduino_is_body_hash_command()
// The '#' lines the body acts on: the dome's sleep and wake sync, the body's
// own heartbeat echoed back, the dome's Stop, and the dome's answer to a WiFi
// share. Every other '#' line is the dome's.
//
// One home for the list, read by the body handler and the ownership resolver
// alike, so the list the body answers and the list it executes cannot differ.
// It matches the whole head of a line, up to its first ',' or its end, so a
// line with fields (#APWF,ok) is covered and #APSLX is still not #APSL.
// Slices 4b and 19a add only their heads.
// -----------------------------------------------------------------------------
inline bool marcduino_is_body_hash_command(const char* line) {
    static const char* const kBodyHashHeads[] = {"#APSL", "#APWU", kDomeLinkHeadPaHb, kDomeLinkHeadApSt,
                                                 kDomeLinkHeadApWf};
    for (const char* head : kBodyHashHeads) {
        if (domeLinkHeadIs(line, head)) {
            return true;
        }
    }
    return false;
}

// -----------------------------------------------------------------------------
// marcduino_mv_value_to_pulse_us()
// Convert `:MVxxdddd` values to servo pulse width in microseconds.
//
// Marcduino direct numeric semantics:
//   - 0000-0180 => degrees across the configured servo pulse range
//   - above SERVO_PULSE_MIN_US (500) => direct microseconds
//
// Inputs are not clamped here. Caller-side validation decides what ranges are
// accepted; this helper only models the conversion rule.
// -----------------------------------------------------------------------------
inline uint16_t marcduino_mv_value_to_pulse_us(int value) {
    if (value > (int)SERVO_PULSE_MIN_US) {
        return (uint16_t)value;
    }

    uint16_t range_us = SERVO_PULSE_MAX_US - SERVO_PULSE_MIN_US;
    return (uint16_t)(SERVO_PULSE_MIN_US + ((value * range_us) / 180));
}

// -----------------------------------------------------------------------------
// marcduino_sequence_id_valid()
// Return true if seqId is a valid body sequence (30-36 inclusive).
// -----------------------------------------------------------------------------
inline bool marcduino_sequence_id_valid(int seq_id) {
    return seq_id >= 30 && seq_id <= 36;
}

// -----------------------------------------------------------------------------
// Full-droid sequence decomposition for body-local actions.
//
// audioDollarCmd:
//   - nullptr => no local audio trigger
//   - "$X"    => queue this audio command to AudioTask
//
// bodySeqId:
//   - -1      => no local body routine
//   - 30 / 31 => start that body routine, :SE30 / :SE31 -- a Factory Sequence
//                built from Body Steps (sequenceBodyRoutineName(), ADR 0049)
// -----------------------------------------------------------------------------
struct FullDroidBodyAction {
    const char* audioDollarCmd;
    int         bodySeqId;
};

inline FullDroidBodyAction marcduino_full_droid_body_actions(int seq_id) {
    switch (seq_id) {
        case 1:
            return {"$S", 30};
        case 2:
            return {nullptr, 31};
        case 3:
            return {nullptr, 31};
        case 4:
            return {nullptr, 31};
        case 5:
            return {"$c", 31};
        case 6:
            return {"$F", 30};
        case 7:
            return {"$C", 31};
        case 8:
            return {"$L", 30};
        case 9:
            return {"$D", 31};
        case 15:
            return {"$S", -1};
        case 16:
            return {nullptr, 31};
        default:
            return {nullptr, -1};
    }
}
