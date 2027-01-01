// =============================================================================
// astropixels/src/link/line_reader.h
//
// The dome's line readers, pure: the slip ring (Serial2, 9600 8N1), UDP 4901
// and USB (UART0, 115200) hand their bytes here, and get back whole lines.
//
//   - A line is at most kDomeLineMax characters. A longer one is dropped
//     whole and counted once, so no start of it ever runs; three entrances of
//     the previous dome firmware cut such a line and ran what was left.
//   - CR or LF ends a line, so CRLF is one line end and an empty line is none.
//   - A NUL inside a slip-ring or USB line refuses the whole line: no start
//     of it runs.
//   - On the slip ring, bytes outside printable ASCII before a line's first
//     printable byte are dropped: a glitch on the wire while the body hands
//     its UART back and forth between probes must not spoil the next #PAHB.
//     Every link and MarcDuino line is printable, so nothing valid is lost.
//   - A UDP packet carries several lines, split at NUL, CR or LF, and its end
//     ends its last line.
//   - USB carries the log too, and whatever the port held at power-on: its
//     reader starts mid-line, and hands on MarcDuino lines only.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "dome_link_lines.h"

constexpr size_t kDomeLineMax = kDomeLinkLineMax;

struct DomeLineReader {
    char line[kDomeLineMax + 1];  // the line, after kLine, until the next byte
    uint8_t len;
    bool overlong;   // this line passed kDomeLineMax: dropped at its end
    bool refused;    // this line held a NUL: dropped at its end
    bool midLine;    // drop everything up to the next line end, uncounted
    bool dropLeadingNoise;  // the slip ring: see domeLineReaderDropLeadingNoise()
};

enum class DomeLineFeed : uint8_t {
    kNone,      // the byte was taken; no line ended
    kLine,      // a line ended: reader.line holds it
    kOverflow,  // a line too long ended, and was dropped
    kRefused,   // a line with a NUL in it ended, and was dropped
};

// One byte from a stream entrance.
DomeLineFeed domeLineReaderPut(DomeLineReader& reader, char c);

// The reader drops what it holds until the next line end, and counts none of
// it: USB at power-on, where the port may hold half a line or noise.
void domeLineReaderStartMidLine(DomeLineReader& reader);

// The reader drops every byte outside printable ASCII that comes before a
// line's first printable byte, NUL included; a NUL after it still refuses the
// line. The slip ring's reader, set once.
void domeLineReaderDropLeadingNoise(DomeLineReader& reader);

// Clears every byte of the reader's line, and no more: the line in progress
// is dropped and its place kept. A shorter line leaves the tail of a longer
// one behind in line[], so after a line that carried a WiFi share the link
// task wipes its reader (line_table.h DomeLineEffects::wipeLine).
void domeLineReaderWipe(DomeLineReader& reader);

using DomeLineSink = void (*)(const char* line, void* ctx);

// One UDP packet: each line in it goes to sink. mayBeCut says the packet
// filled the receive buffer, so its last unended line may be the start of a
// longer one, and is dropped. Returns the lines dropped as too long. Its own
// reader is wiped before it returns, so no line of the packet is left on the
// stack.
uint32_t domeLinePacketSplit(const uint8_t* data, size_t len, bool mayBeCut, DomeLineSink sink, void* ctx);

// Whether USB hands this line on: a MarcDuino line (it starts with one of
// : # $ @ * % !) of printable ASCII. A log line read back, a console word or
// noise is not one.
bool domeUsbLineTaken(const char* line);
