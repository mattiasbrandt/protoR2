// =============================================================================
// astropixels/src/link/line_reader.cpp
//
// The dome's line readers (line_reader.h).
// =============================================================================

#include "line_reader.h"

#include <string.h>

namespace {

DomeLineFeed endLine(DomeLineReader& r) {
    const bool overlong = r.overlong;
    const bool refused = r.refused;
    const bool midLine = r.midLine;
    const uint8_t len = r.len;
    r.len = 0;
    r.overlong = false;
    r.refused = false;
    r.midLine = false;
    if (midLine) {
        return DomeLineFeed::kNone;
    }
    if (overlong) {
        return DomeLineFeed::kOverflow;
    }
    if (refused) {
        return DomeLineFeed::kRefused;
    }
    if (len == 0) {
        return DomeLineFeed::kNone;
    }
    r.line[len] = '\0';
    return DomeLineFeed::kLine;
}

DomeLineFeed put(DomeLineReader& r, char c, bool nulEnds) {
    if (c == '\r' || c == '\n' || (nulEnds && c == '\0')) {
        return endLine(r);
    }
    if (r.midLine || r.overlong) {
        return DomeLineFeed::kNone;
    }
    if (r.dropLeadingNoise && r.len == 0 && !r.refused && (c < ' ' || c > '~')) {
        return DomeLineFeed::kNone;
    }
    if (c == '\0') {
        r.refused = true;
        return DomeLineFeed::kNone;
    }
    if (r.len >= kDomeLineMax) {
        r.overlong = true;
        return DomeLineFeed::kNone;
    }
    r.line[r.len++] = c;
    return DomeLineFeed::kNone;
}

}  // namespace

DomeLineFeed domeLineReaderPut(DomeLineReader& reader, char c) {
    return put(reader, c, /*nulEnds=*/false);
}

void domeLineReaderStartMidLine(DomeLineReader& reader) {
    reader.len = 0;
    reader.overlong = false;
    reader.refused = false;
    reader.midLine = true;
}

void domeLineReaderDropLeadingNoise(DomeLineReader& reader) {
    reader.dropLeadingNoise = true;
}

void domeLineReaderWipe(DomeLineReader& reader) {
    volatile char* p = reader.line;
    for (size_t i = 0; i < sizeof(reader.line); i++) {
        p[i] = '\0';
    }
    reader.len = 0;
    reader.overlong = false;
    reader.refused = false;
}

uint32_t domeLinePacketSplit(const uint8_t* data, size_t len, bool mayBeCut, DomeLineSink sink, void* ctx) {
    DomeLineReader reader = {};
    uint32_t overflows = 0;
    for (size_t i = 0; i < len; i++) {
        switch (put(reader, (char)data[i], /*nulEnds=*/true)) {
            case DomeLineFeed::kLine:
                sink(reader.line, ctx);
                break;
            case DomeLineFeed::kOverflow:
                overflows++;
                break;
            case DomeLineFeed::kRefused:  // a packet's NUL ends a line instead
            case DomeLineFeed::kNone:
                break;
        }
    }
    // What is left after the last line end: the packet's own last line, unless
    // the socket may have cut it, or it is already too long.
    if (reader.len > 0 || reader.overlong) {
        if (mayBeCut) {
            overflows++;
        } else {
            switch (endLine(reader)) {
                case DomeLineFeed::kLine:
                    sink(reader.line, ctx);
                    break;
                case DomeLineFeed::kOverflow:
                    overflows++;
                    break;
                case DomeLineFeed::kRefused:
                case DomeLineFeed::kNone:
                    break;
            }
        }
    }
    domeLineReaderWipe(reader);
    return overflows;
}

bool domeUsbLineTaken(const char* line) {
    if (line == nullptr || line[0] == '\0' || strchr(":#$@*%!", line[0]) == nullptr) {
        return false;
    }
    for (const char* c = line; *c != '\0'; c++) {
        if (*c < ' ' || *c > '~') {
            return false;
        }
    }
    return true;
}
