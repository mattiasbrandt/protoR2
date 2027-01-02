// =============================================================================
// astropixels/src/health/detail.cpp
//
// GET /api/health/detail and GET /api/health (detail.h). Pure.
// =============================================================================

#include "detail.h"

#include <stdio.h>

#include "../web/dome_json.h"
#include "dome_result.h"
#include "sources.h"
#include "web_json_slice_writer.h"

namespace {

// The one copy the filler reads. Web server task only (detail.h).
DomeHealthDetail s_detail = {};

void appendInt(JsonSliceWriter& w, long value) {
    if (value < 0) {
        w.append('-');
        w.appendUint((unsigned long)(-(value + 1)) + 1UL);
    } else {
        w.appendUint((unsigned long)value);
    }
}

// The body's age rule (src/web/status_json.cpp): -1 for never, else the time
// since, as a 32-bit signed value.
void appendAge(JsonSliceWriter& w, uint32_t lastMs, uint32_t nowMs) {
    appendInt(w, lastMs == 0 ? -1L : (long)(int32_t)(nowMs - lastMs));
}

void key(JsonSliceWriter& w, const char* name, bool first = false) {
    if (!first) {
        w.append(',');
    }
    w.append('"');
    w.append(name);
    w.append("\":");
}

void keyUint(JsonSliceWriter& w, const char* name, unsigned long value, bool first = false) {
    key(w, name, first);
    w.appendUint(value);
}

void keyInt(JsonSliceWriter& w, const char* name, long value, bool first = false) {
    key(w, name, first);
    appendInt(w, value);
}

void keyAge(JsonSliceWriter& w, const char* name, uint32_t lastMs, uint32_t nowMs) {
    key(w, name);
    appendAge(w, lastMs, nowMs);
}

void keyString(JsonSliceWriter& w, const char* name, const char* value, bool first = false) {
    key(w, name, first);
    w.appendJsonString(value);
}

void writeSignal(JsonSliceWriter& w, const DomeHealthSignal& s, bool first) {
    if (!first) {
        w.append(',');
    }
    w.append('{');
    keyString(w, "id", s.id, true);
    keyString(w, "state", domeHealthStateWord(s.state));
    keyString(w, "code", domeHealthCodeName(s.code));
    w.append('}');
}

void writeSignals(JsonSliceWriter& w, const DomeHealthDetail& d) {
    key(w, "signals");
    w.append('[');
    DomeHealthSignal signals[kDomeHealthSourceSignalsMax];
    static_assert(kDomeCoreSignalCount <= kDomeHealthSourceSignalsMax, "the core's signals fit the buffer");
    domeHealthJudgeCore(domeHealthDetailCore(d), d.uptimeMs, signals);
    bool first = true;
    for (size_t i = 0; i < kDomeCoreSignalCount; i++) {
        writeSignal(w, signals[i], first);
        first = false;
    }
    for (const DomeHealthSource* source = kDomeHealthSources; source->id != nullptr; source++) {
        const uint8_t n =
            source->judge(DomeHealthFrom::kSnapshot, d.uptimeMs, signals, kDomeHealthSourceSignalsMax);
        for (uint8_t i = 0; i < n && i < kDomeHealthSourceSignalsMax; i++) {
            writeSignal(w, signals[i], false);
        }
    }
    w.append(']');
}

void writeMemory(JsonSliceWriter& w, const DomeHealthDetail& d) {
    key(w, "memory");
    w.append('{');
    keyUint(w, "heapFree", d.heap.free, true);
    keyUint(w, "heapMin", d.heap.minEver);
    keyUint(w, "heapLargestBlock", d.heap.largest);
    keyUint(w, "heapLargest8bit", d.heapLargest8bit);
    keyUint(w, "allocBlocks", d.allocBlocks);
    // The body's /api/profiler form. Formatted from the copy, so each chunk's
    // re-walk writes the same digits.
    char ratio[16];
    snprintf(ratio, sizeof(ratio), "%.3f", (double)d.fragRatio);
    key(w, "fragRatio");
    w.append(ratio);
    keyUint(w, "failedAllocs", d.failedAlloc.count);
    keyAge(w, "failedAllocAgeMs", d.failedAlloc.count > 0 ? d.failedAlloc.lastMs : 0, d.uptimeMs);
    // As /api/profiler: only once something has failed. Decode the PCs with
    // xtensa-esp32-elf-addr2line against the image's firmware.elf.
    if (d.failedAlloc.count > 0) {
        key(w, "lastFail");
        w.append('{');
        keyUint(w, "size", d.failedAlloc.lastSize, true);
        keyUint(w, "caps", d.failedAlloc.lastCaps);
        key(w, "bt");
        w.append('[');
        for (uint8_t i = 0; i < d.failedAlloc.btDepth && i < FAILED_ALLOC_BT_MAX; i++) {
            char pc[16];
            snprintf(pc, sizeof(pc), "%s\"0x%08lx\"", i == 0 ? "" : ",", (unsigned long)d.failedAlloc.bt[i]);
            w.append(pc);
        }
        w.append("]}");
    }
    w.append('}');
}

void writeWeb(JsonSliceWriter& w, const DomeHealthDetail& d) {
    const DomeWebReading& web = d.web;
    const uint32_t now = d.uptimeMs;
    key(w, "web");
    w.append('{');
    keyInt(w, "inflightRequests", web.inflightRequests, true);
    keyInt(w, "inflightRequestsPeak", web.inflightRequestsPeak);
    keyUint(w, "refusedInflightCap", web.refusedInflightCap);
    keyUint(w, "refusedHeapFloor", web.refusedHeapFloor);
    keyUint(w, "refusedHeapFloorDiag", web.refusedHeapFloorDiag);
    keyUint(w, "busyRecoveryPagesServed", web.busyRecoveryPagesServed);
    keyUint(w, "tcpAcceptRejectHeap", web.tcpAcceptRejectHeap);
    keyUint(w, "tcpAcceptRejectRate", web.tcpAcceptRejectRate);
    keyAge(w, "tcpAcceptRejectAgeMs", web.acceptRejectLastMs, now);
    keyUint(w, "acceptGuardLastUs", web.acceptGuardLastUs);
    keyUint(w, "acceptGuardMaxUs", web.acceptGuardMaxUs);
    keyUint(w, "acceptRejectLargestBlock", web.acceptRejectLargestBlock);
    keyInt(w, "acceptMinLargestBlockSeen",
           web.acceptMinLargestBlockSeen == UINT32_MAX ? -1L : (long)(int32_t)web.acceptMinLargestBlockSeen);
    keyUint(w, "httpSocketsAccepted", web.httpSocketsAccepted);
    keyInt(w, "httpSocketsOpen", web.httpSocketsOpen);
    keyInt(w, "httpSocketsOpenPeak", web.httpSocketsOpenPeak);
    keyUint(w, "httpSocketsUntracked", web.httpSocketsUntracked);
    keyUint(w, "httpRequestsServed", web.httpRequestsServed);
    keyUint(w, "responseDeadlineClosures", web.responseDeadlineClosures);
    keyAge(w, "responseDeadlineAgeMs", web.responseDeadlineClosures > 0 ? web.responseDeadlineLastMs : 0, now);
    keyUint(w, "responseLastMs", web.responseLastMs);
    keyUint(w, "responseMaxMs", web.responseMaxMs);
    keyUint(w, "sendRetriesWindow", web.sendRetriesWindow);
    keyUint(w, "sendRetriesMemory", web.sendRetriesMemory);
    keyUint(w, "sendRetryMaxMs", web.sendRetryMaxMs);
    keyUint(w, "sseClients", web.sseClients);
    keyUint(w, "sseClientsPeak", web.sseClientsPeak);
    keyUint(w, "refusedSseCap", web.refusedSseCap);
    keyUint(w, "sseEvicted", web.sseEvicted);
    keyAge(w, "sseEvictAgeMs", web.sseEvictLastMs, now);
    keyUint(w, "originRefused", web.originRefused);
    // What turned the web signal amber: the counter that rose last, and when.
    keyString(w, "lastRefusalBy", domeWebRefusalKey(web.lastRefusalBy));
    keyAge(w, "lastRefusalAgeMs", web.lastRefusalMs, now);
    w.append('}');
}

void writeLoop(JsonSliceWriter& w, const DomeHealthDetail& d) {
    const DomeLoopSnapshot& loop = d.loop;
    key(w, "loop");
    w.append('{');
    keyUint(w, "lastUs", loop.work.lastUs, true);
    keyUint(w, "maxUs", loop.work.maxUs);
    keyUint(w, "maxAtMs", loop.work.maxAtMs);
    keyUint(w, "recentMaxUs", domeTimingRecentMaxUs(loop.work, d.uptimeMs));
    keyUint(w, "overBudget", loop.work.overBudget.count);
    keyUint(w, "gapLastUs", loop.gap.lastUs);
    keyUint(w, "gapRecentMaxUs", domeTimingRecentMaxUs(loop.gap, d.uptimeMs));
    keyUint(w, "gapMaxUs", loop.gap.maxUs);
    keyUint(w, "gapMaxAtMs", loop.gap.maxAtMs);
    keyUint(w, "gapsOverBudget", loop.gap.overBudget.count);
    keyUint(w, "busyPct", loop.busyPct);
    w.append('}');
}

void writeCpu(JsonSliceWriter& w, const DomeHealthDetail& d) {
    key(w, "cpu");
    if (!d.cpuRead) {
        w.append("null");
        return;
    }
    w.append('{');
    keyUint(w, "core0", d.cpuPct[0], true);
    keyUint(w, "core1", d.cpuPct[1]);
    w.append('}');
}

void writeStacks(JsonSliceWriter& w, const DomeHealthDetail& d) {
    key(w, "stacks");
    w.append('[');
    for (size_t i = 0; i < kDomeTaskCount; i++) {
        const DomeStackReading& s = d.stacks[i];
        if (i > 0) {
            w.append(',');
        }
        w.append('{');
        keyString(w, "name", s.name, true);
        key(w, "freeBytes");
        if (s.read) {
            w.appendUint(s.freeBytes);
        } else {
            w.append("null");
        }
        keyUint(w, "stackBytes", s.stackBytes);
        w.append('}');
    }
    w.append(']');
}

void writeQueues(JsonSliceWriter& w, const DomeHealthDetail& d) {
    key(w, "queues");
    w.append('[');
    for (size_t i = 0; i < kDomeQueueCount; i++) {
        const DomeQueueReading& q = d.queues[i];
        if (i > 0) {
            w.append(',');
        }
        w.append('{');
        keyString(w, "id", q.id, true);
        keyUint(w, "depth", q.depth);
        keyUint(w, "capacity", q.capacity);
        keyUint(w, "drops", q.drops.count);
        keyAge(w, "dropAgeMs", q.drops.lastRiseMs, d.uptimeMs);
        w.append('}');
    }
    w.append(']');
    keyUint(w, "queueOverflowCount", d.queueOverflowCount);
}

void writeSources(JsonSliceWriter& w) {
    key(w, "sources");
    w.append('{');
    bool first = true;
    for (const DomeHealthSource* source = kDomeHealthSources; source->id != nullptr; source++) {
        if (!first) {
            w.append(',');
        }
        first = false;
        source->fill(w);
    }
    w.append('}');
}

void writeDetail(JsonSliceWriter& w, const DomeHealthDetail& d) {
    w.append('{');
    keyString(w, "firmware", "protor2astropixels", true);
    keyString(w, "firmwareVersion", d.firmwareVersion);
    keyUint(w, "uptimeMs", d.uptimeMs);
    keyString(w, "resetReason", d.resetReason);
    writeSignals(w, d);
    writeMemory(w, d);
    writeWeb(w, d);
    writeLoop(w, d);
    writeCpu(w, d);
    writeStacks(w, d);
    writeQueues(w, d);
    writeSources(w);
    w.append('}');
}

}  // namespace

DomeCoreReading domeHealthDetailCore(const DomeHealthDetail& d) {
    DomeCoreReading r = {};
    r.memoryRead = true;
    r.heapLargestBlock = d.heap.largest;
    r.failedAllocs = d.failedAlloc.count;
    r.failedAllocLastMs = d.failedAlloc.lastMs;
    r.loopRead = d.loop.gapTimed;
    r.loopGapRecentMaxUs = domeTimingRecentMaxUs(d.loop.gap, d.uptimeMs);
    for (const DomeStackReading& s : d.stacks) {
        if (s.read && (!r.stacksRead || s.freeBytes < r.stackLeastFreeBytes)) {
            r.stackLeastFreeBytes = s.freeBytes;
            r.stacksRead = true;
        }
    }
    r.webRead = true;
    r.webLastRefusalMs = d.web.lastRefusalMs;
    return r;
}

void domeHealthDetailGet(WebRequest& req, const DomeHealthPort& port) {
    port.read(&s_detail);
    for (const DomeHealthSource* source = kDomeHealthSources; source->id != nullptr; source++) {
        source->snapshot();
    }
    if (!req.sendChunked("application/json", domeHealthDetailFill)) {
        char body[kDomeResultJsonMax];
        domeResultFormat(body, sizeof(body), DomeResult::kBusy, DomeWhy::kNone);
        req.send(503, "application/json", body);
    }
}

size_t domeHealthDetailFill(uint8_t* out, size_t capacity, size_t offset) {
    JsonSliceWriter w(out, capacity, offset);
    writeDetail(w, s_detail);
    return w.written();
}

bool domeHealthBriefFormat(char* out, size_t outSize, const DomeHealthBrief& b) {
    if (out == nullptr || outSize == 0) {
        return false;
    }
    char reason[32];
    if (domeJsonString(reason, sizeof(reason), b.resetReason) == 0) {
        out[0] = '\0';
        return false;
    }
    const int written = snprintf(
        out, outSize,
        "{\"wifiConnected\":%s,\"wifiClientConnected\":%s,\"wifiRssi\":%d,\"heapFree\":%lu,\"heapMin\":%lu,"
        "\"heapLargestBlock\":%lu,\"heapLargest8bit\":%lu,\"allocBlocks\":%lu,\"httpSocketsOpen\":%d,"
        "\"sseClients\":%lu,\"uptimeMs\":%lu,\"resetReason\":%s}",
        b.wifiConnected ? "true" : "false", b.wifiClientConnected ? "true" : "false", b.wifiRssi,
        (unsigned long)b.heap.free, (unsigned long)b.heap.minEver, (unsigned long)b.heap.largest,
        (unsigned long)b.heapLargest8bit, (unsigned long)b.allocBlocks, b.httpSocketsOpen,
        (unsigned long)b.sseClients, (unsigned long)b.uptimeMs, reason);
    if (written <= 0 || (size_t)written >= outSize) {
        out[0] = '\0';
        return false;
    }
    return true;
}
