// =============================================================================
// astropixels/src/health/judge.cpp
//
// The core judge and the summary (judge.h). Pure.
// =============================================================================

#include "judge.h"

namespace {

DomeHealthSignal signalOf(const char* id, DomeHealthState state, DomeHealthCode code) {
    return {id, state, code};
}

DomeHealthSignal notRead(const char* id) {
    return signalOf(id, DomeHealthState::kOff, DomeHealthCode::not_read);
}

bool within(uint32_t lastMs, uint32_t nowMs, uint32_t windowMs) {
    return lastMs != 0 && (uint32_t)(nowMs - lastMs) <= windowMs;
}

DomeHealthSignal judgeMemory(const DomeCoreReading& r, uint32_t nowMs) {
    if (!r.memoryRead) {
        return notRead("memory");
    }
    // A failure that happened outranks a block that is only small: it names
    // what went wrong, where the heap figure only says it might.
    if (r.failedAllocs > 0 && within(r.failedAllocLastMs, nowMs, kDomeHealthAllocFailedWindowMs)) {
        return signalOf("memory", DomeHealthState::kFail, DomeHealthCode::alloc_failed);
    }
    if (r.heapLargestBlock <= kDomeHealthHeapCriticalBytes) {
        return signalOf("memory", DomeHealthState::kFail, DomeHealthCode::heap_critical);
    }
    if (r.heapLargestBlock <= kDomeHealthHeapLowBytes) {
        return signalOf("memory", DomeHealthState::kWarn, DomeHealthCode::heap_low);
    }
    return signalOf("memory", DomeHealthState::kOk, DomeHealthCode::ok);
}

DomeHealthSignal judgeLoop(const DomeCoreReading& r) {
    if (!r.loopRead) {
        return notRead("loop");
    }
    if (r.loopGapRecentMaxUs > kDomeHealthLoopStalledGapUs) {
        return signalOf("loop", DomeHealthState::kFail, DomeHealthCode::loop_stalled);
    }
    if (r.loopGapRecentMaxUs > kDomeHealthLoopSlowGapUs) {
        return signalOf("loop", DomeHealthState::kWarn, DomeHealthCode::loop_slow);
    }
    return signalOf("loop", DomeHealthState::kOk, DomeHealthCode::ok);
}

DomeHealthSignal judgeStacks(const DomeCoreReading& r) {
    if (!r.stacksRead) {
        return notRead("stacks");
    }
    if (r.stackLeastFreeBytes <= kDomeHealthStackCriticalBytes) {
        return signalOf("stacks", DomeHealthState::kFail, DomeHealthCode::stack_critical);
    }
    if (r.stackLeastFreeBytes <= kDomeHealthStackLowBytes) {
        return signalOf("stacks", DomeHealthState::kWarn, DomeHealthCode::stack_low);
    }
    return signalOf("stacks", DomeHealthState::kOk, DomeHealthCode::ok);
}

DomeHealthSignal judgeWeb(const DomeCoreReading& r, uint32_t nowMs) {
    if (!r.webRead) {
        return notRead("web");
    }
    if (within(r.webLastRefusalMs, nowMs, kDomeHealthWebRefusedWindowMs)) {
        return signalOf("web", DomeHealthState::kWarn, DomeHealthCode::web_refused);
    }
    return signalOf("web", DomeHealthState::kOk, DomeHealthCode::ok);
}

void addCode(DomeHealthCode* codes, uint8_t& count, DomeHealthCode code) {
    for (uint8_t i = 0; i < count; i++) {
        if (codes[i] == code) {
            return;
        }
    }
    if (count < kDomeHealthCodesMax) {
        codes[count++] = code;
    }
}

}  // namespace

void domeHealthJudgeCore(const DomeCoreReading& reading, uint32_t nowMs, DomeHealthSignal* out) {
    if (out == nullptr) {
        return;
    }
    out[0] = judgeMemory(reading, nowMs);
    out[1] = judgeLoop(reading);
    out[2] = judgeStacks(reading);
    out[3] = judgeWeb(reading, nowMs);
}

DomeHealthTally domeHealthTallyStart() {
    DomeHealthTally t = {};
    t.worst = DomeHealthState::kOff;
    return t;
}

void domeHealthTallyAdd(DomeHealthTally& tally, const DomeHealthSignal* signals, size_t count) {
    if (signals == nullptr) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        const DomeHealthSignal& s = signals[i];
        if (domeHealthStateRank(s.state) > domeHealthStateRank(tally.worst)) {
            tally.worst = s.state;
        }
        if (s.state == DomeHealthState::kFail) {
            addCode(tally.fail, tally.failCount, s.code);
        } else if (s.state == DomeHealthState::kWarn) {
            addCode(tally.warn, tally.warnCount, s.code);
        }
    }
}

DomeHealthSummary domeHealthTallySummary(const DomeHealthTally& tally) {
    DomeHealthSummary s = {};
    s.judged = true;
    s.worst = tally.worst;
    for (uint8_t i = 0; i < tally.failCount; i++) {
        addCode(s.codes, s.codeCount, tally.fail[i]);
    }
    for (uint8_t i = 0; i < tally.warnCount; i++) {
        addCode(s.codes, s.codeCount, tally.warn[i]);
    }
    return s;
}

DomeHealthSummary domeHealthSummarize(const DomeHealthSignal* signals, size_t count) {
    DomeHealthTally tally = domeHealthTallyStart();
    domeHealthTallyAdd(tally, signals, count);
    return domeHealthTallySummary(tally);
}

const char* domeWebRefusalKey(DomeWebRefusal refusal) {
    switch (refusal) {
        case DomeWebRefusal::kRefusedInflightCap:
            return "refusedInflightCap";
        case DomeWebRefusal::kRefusedHeapFloor:
            return "refusedHeapFloor";
        case DomeWebRefusal::kRefusedHeapFloorDiag:
            return "refusedHeapFloorDiag";
        case DomeWebRefusal::kTcpAcceptRejectHeap:
            return "tcpAcceptRejectHeap";
        case DomeWebRefusal::kTcpAcceptRejectRate:
            return "tcpAcceptRejectRate";
        case DomeWebRefusal::kResponseDeadlineClosures:
            return "responseDeadlineClosures";
        case DomeWebRefusal::kNone:
        default:
            return "";
    }
}

void domeWebRefusalTrack(DomeWebRefusalTrack& track, const DomeWebRefusals& now, uint32_t nowMs) {
    const struct {
        uint32_t before;
        uint32_t after;
        DomeWebRefusal which;
    } counters[] = {
        {track.last.refusedInflightCap, now.refusedInflightCap, DomeWebRefusal::kRefusedInflightCap},
        {track.last.refusedHeapFloor, now.refusedHeapFloor, DomeWebRefusal::kRefusedHeapFloor},
        {track.last.refusedHeapFloorDiag, now.refusedHeapFloorDiag, DomeWebRefusal::kRefusedHeapFloorDiag},
        {track.last.tcpAcceptRejectHeap, now.tcpAcceptRejectHeap, DomeWebRefusal::kTcpAcceptRejectHeap},
        {track.last.tcpAcceptRejectRate, now.tcpAcceptRejectRate, DomeWebRefusal::kTcpAcceptRejectRate},
        {track.last.responseDeadlineClosures, now.responseDeadlineClosures,
         DomeWebRefusal::kResponseDeadlineClosures},
    };
    for (const auto& c : counters) {
        if (c.after != c.before) {
            track.lastRiseMs = nowMs != 0 ? nowMs : 1U;
            track.lastRiseBy = c.which;
            break;
        }
    }
    track.last = now;
}
