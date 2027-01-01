// =============================================================================
// astropixels/src/web/dome_json.h
//
// A JSON string for text the dome did not write itself: a network name is any
// 32 bytes, quotes, backslashes and control characters included. Pure.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdio.h>

// The most one input byte takes when written: a control character as \u00XX.
constexpr size_t kDomeJsonEscapeMax = 6;

// Writes text as a quoted JSON string into out. Returns the length written, or
// 0, with out empty, when it does not fit: never a cut string.
inline size_t domeJsonString(char* out, size_t outSize, const char* text) {
    if (out == nullptr || outSize == 0) {
        return 0;
    }
    size_t n = 0;
    const auto put = [&](char c) {
        if (n + 1 >= outSize) {
            return false;
        }
        out[n++] = c;
        return true;
    };
    bool fits = put('"');
    for (const char* p = text != nullptr ? text : ""; fits && *p != '\0'; p++) {
        const unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            fits = put('\\') && put((char)c);
        } else if (c < 0x20) {
            char hex[7];
            snprintf(hex, sizeof(hex), "\\u%04x", (unsigned)c);
            for (size_t i = 0; fits && hex[i] != '\0'; i++) {
                fits = put(hex[i]);
            }
        } else {
            fits = put((char)c);
        }
    }
    fits = fits && put('"');
    if (!fits) {
        out[0] = '\0';
        return 0;
    }
    out[n] = '\0';
    return n;
}
