// =============================================================================
// include/dome_result.h
//
// The one answer table of protoR2astropixels, the Dome Controller firmware
// (ADR 0072). Every dome route answers with one of these words, and a
// `blocked` answer says why. The body's dome sections and the dome's own
// pages read the same words, and astropixels/web/shared/dome_words.js turns
// each into the sentence a builder reads: there is one spelling of each word,
// here, and one wording module, there.
//
// The answer shape, always status 200:
//
//     {"ok":true,"recognized":true,"result":"ok"}
//     {"ok":false,"recognized":false,"result":"unknown"}
//     {"ok":false,"recognized":true,"result":"blocked","why":"estop"}
//
// `recognized` is false only for `unknown`, and `why` is present only with
// `blocked`. The upload routes are the one exception to the status: they keep
// the status codes data/update_flow.js reads, and carry `result` (and `why`)
// beside them.
//
// A later change appends a `why` value here in the change that needs it, and
// its sentence to dome_words.js. It never adds a second spelling ("bad_value")
// or a second wording file: the body pages read both firmwares' answers.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

enum class DomeResult : uint8_t {
    kOk,
    kUnknown,
    kBadValue,
    kTooLong,
    kAsleep,
    kBusy,
    kBlocked,
};

// Why a `blocked` answer was refused. kNone goes with every other word.
enum class DomeWhy : uint8_t {
    kNone,
    kNotSetUp,
    kEstop,
    kNotFitted,
    kOutOfService,
    kNotFromBody,
    kMoving,
    kMemory,
    kBackupInProgress,
    kWrongFirmware,
    kNoPreviousVersion,
    kNeedsSlipRing,
};

// Indexed by DomeResult. Written with a space, never an underscore.
constexpr const char* const kDomeResultWords[] = {
    "ok", "unknown", "bad value", "too long", "asleep", "busy", "blocked",
};
constexpr size_t kDomeResultWordCount = sizeof(kDomeResultWords) / sizeof(kDomeResultWords[0]);
static_assert(kDomeResultWordCount == (size_t)DomeResult::kBlocked + 1,
              "every DomeResult has its word");

// Indexed by DomeWhy; kNone has no word.
constexpr const char* const kDomeWhyWords[] = {
    "",
    "not set up",
    "estop",
    "not fitted",
    "out of service",
    "not from the body",
    "moving",
    "memory",
    "backup in progress",
    "wrong firmware",
    "no previous version",
    "needs the slip ring",
};
constexpr size_t kDomeWhyWordCount = sizeof(kDomeWhyWords) / sizeof(kDomeWhyWords[0]);
static_assert(kDomeWhyWordCount == (size_t)DomeWhy::kNeedsSlipRing + 1,
              "every DomeWhy has its word");

// True when a and b spell the same word. constexpr, so a route whose answers
// are string literals (the upload routes, include/api_upload.h) can prove at
// compile time that it spells each word as this table does.
constexpr bool domeWordEquals(const char* a, const char* b) {
    return *a == *b && (*a == '\0' || domeWordEquals(a + 1, b + 1));
}

// Every answer a dome route gives through domeResultFormat() is this status.
constexpr int kDomeResultStatus = 200;

inline const char* domeResultWord(DomeResult result) {
    const size_t i = (size_t)result;
    return i < kDomeResultWordCount ? kDomeResultWords[i] : kDomeResultWords[(size_t)DomeResult::kUnknown];
}

inline const char* domeWhyWord(DomeWhy why) {
    const size_t i = (size_t)why;
    return i < kDomeWhyWordCount ? kDomeWhyWords[i] : "";
}

// The longest answer: `blocked` with the longest why, and its terminator.
constexpr size_t kDomeResultJsonMax = 96;

// Writes the answer for `result` into out. `why` is written only for kBlocked,
// and a kBlocked without a why is written as `unknown`: a refusal that cannot
// say why is not an answer a builder can act on, and the table never holds
// one. Returns the length written, or 0 when out is too small.
inline size_t domeResultFormat(char* out, size_t outSize, DomeResult result, DomeWhy why) {
    if (out == nullptr || outSize == 0) {
        return 0;
    }
    if (result == DomeResult::kBlocked && why == DomeWhy::kNone) {
        result = DomeResult::kUnknown;
    }
    const bool ok = result == DomeResult::kOk;
    const bool recognized = result != DomeResult::kUnknown;
    int written;
    if (result == DomeResult::kBlocked) {
        written = snprintf(out, outSize,
                           "{\"ok\":false,\"recognized\":true,\"result\":\"%s\",\"why\":\"%s\"}",
                           domeResultWord(result), domeWhyWord(why));
    } else {
        written = snprintf(out, outSize, "{\"ok\":%s,\"recognized\":%s,\"result\":\"%s\"}",
                           ok ? "true" : "false", recognized ? "true" : "false",
                           domeResultWord(result));
    }
    if (written <= 0 || (size_t)written >= outSize) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)written;
}
