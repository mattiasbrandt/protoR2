// =============================================================================
// src/web/status_json.cpp
//
// formatStatusJson(): the /api/status document written from a captured
// StatusJsonInputs (include/status_json.h). Holds no device dependency, so the
// native suite builds the same document the droid sends (#428). The heap part
// of the capture lives here too, reading through include/heap_reading.h, whose
// native stand-in a test can set.
// =============================================================================

#include "status_json.h"

#include <stdio.h>
#include <string.h>

#include "api_aux_led.h"
#include "audio_sound_member.h"
#include "audio_task.h"
#include "dome_math.h"  // kDomePulseSetting*Us - why one decimal is exact for the sent share
#include "drive_speed_preset.h"
#include "heap_reading.h"
#include "web_admission.h"
#include "web_event_stream.h"
#include "web_response_deadline.h"

// One decimal is exact for the Dome Rotation sent share only while no Dome
// ESC half-range can pass 1,000 us (include/dome_math.h): wider, the smallest
// turn would print 0.0 and read as Stopped on every surface.
static_assert(kDomePulseSettingMaxUs - kDomePulseSettingMinUs <= 1000,
              "a Dome ESC half-range over 1,000 us needs a second decimal on the sent share");

namespace {

// The answer both senders give when the document does not fit.
const char kStatusOverflowBody[] = "{\"ok\":false,\"error\":\"status payload overflow\"}";

// Every RC channel in ELRS mode. The controller reads no input in that mode
// (rcInputStepStartupPlan() starts no decoder for it, the RC_INPUT_ELRS
// comment in include/robot_state.h), so the channel is standby - a
// channel the mode does not use, as rcCh2 is in single SBUS - never not_seen,
// which says a receiver we listen to has not been heard (#402). Operator copy,
// docs/ui-copy-voice.md: the mode and what the droid does in it, nothing more.
const char kRcElrsDetail[] = "ELRS: the droid reads no sticks from it yet.";

// Every RC channel with no Radio Controller fitted: the same standby as ELRS,
// for the same reason (the RC_INPUT_NOT_FITTED comment in
// include/robot_state.h). Only reached if a channel is switched on after the
// Not fitted answer turned them all off.
const char kRcNotFittedDetail[] = "No radio fitted: the droid reads no sticks.";

// The line every RC channel carries in a mode that reads no input at all, or
// nullptr for a mode that reads one. Checked ahead of the PWM and SBUS
// branches, which would otherwise describe a wire nothing listens to.
const char* rcReadsNothingDetail(RcInputMode mode) {
    switch (mode) {
        case RC_INPUT_ELRS:
            return kRcElrsDetail;
        case RC_INPUT_NOT_FITTED:
            return kRcNotFittedDetail;
        default:
            return nullptr;
    }
}

// A PWM channel: the droid reads the pulses on that wire. The state is ready,
// not active - nothing measures whether pulses arrive (data/shell.js shows it
// as UNMEASURED).
const char kRcPwmDetail[] = "PWM: the droid reads this wire.";

// rcCh3..rcCh6 in the SBUS modes: every stick comes over the bus, so these
// wires carry nothing the droid reads.
const char kRcSbusSpareWireDetail[] = "SBUS: the droid reads nothing on this wire.";

const char* domeTransportLabel(DomeLinkTransport transport) {
    switch (transport) {
        case DOME_LINK_TRANSPORT_UART:
            return "uart";
        case DOME_LINK_TRANSPORT_WIFI:
            return "wifi";
        case DOME_LINK_TRANSPORT_DISCONNECTED:
        default:
            return "disconnected";
    }
}

bool appendJsonChunk(char*& pos, size_t& remaining, const char* chunk) {
    if (remaining == 0) {
        return false;
    }

    int n = snprintf(pos, remaining, "%s", chunk);
    if (n <= 0 || n >= (int)remaining) {
        return false;
    }

    pos += n;
    remaining -= (size_t)n;
    return true;
}

bool appendPeripheralStatus(char*& pos, size_t& remaining, const char* key, const char* state,
                            const char* detail) {
    if (remaining == 0) {
        return false;
    }

    int n = snprintf(pos, remaining, ",\"%s\":{\"state\":\"%s\",\"detail\":\"%s\"}", key, state,
                     detail);
    if (n <= 0 || n >= (int)remaining) {
        return false;
    }

    pos += n;
    remaining -= (size_t)n;
    return true;
}

}  // namespace

void captureStatusHeapReadings(StatusJsonInputs* in) {
    if (in == nullptr) {
        return;
    }
    const HeapInternalDataReading dataHeap = heapReadInternalData();
    in->heapFree = dataHeap.free;
    in->heapMin = dataHeap.minEver;
    in->heapLargestBlock = dataHeap.largest;
    in->heapLargest8bit = heapReadBufferLargest();
}

namespace {

// A small writer for formatDomePeerStatus(): no printf and no buffer of its
// own, so the chunk adds no frame to the status builder's measured chain
// (WebEvents, tools/task_stack_recipes.json) beyond its own few words.
struct ChunkWriter {
    char* out;
    size_t size;
    size_t used;
    bool fits;

    void text(const char* s) {
        while (*s != '\0') {
            if (used + 1 >= size) {
                fits = false;
                return;
            }
            out[used++] = *s++;
        }
        out[used] = '\0';
    }

    void number(uint32_t value) {
        char digits[10];
        size_t n = 0;
        do {
            digits[n++] = (char)('0' + value % 10);
            value /= 10;
        } while (value != 0);
        while (n > 0) {
            const char one[2] = {digits[--n], '\0'};
            text(one);
        }
    }
};

}  // namespace

size_t __attribute__((noinline)) formatDomePeerStatus(char* out, size_t outSize, const DomePeerView& peer,
                                                      const DomeWifiShareView& share) {
    if (out == nullptr || outSize == 0) {
        return 0;
    }
    ChunkWriter w = {out, outSize, 0, true};
    out[0] = '\0';
    if (peer.seen && peer.firmware != nullptr) {
        w.text(",\"firmware\":\"");
        w.text(peer.firmware);
        w.text("\"");
    }
    w.text(",\"serves_sections\":");
    w.text(peer.servesSections ? "true" : "false");
    // The version holds a version word's characters only, and the WiFi word
    // is one of dome_link_lines.h's (include/dome_peer.h): nothing to escape.
    w.text(",\"version\":\"");
    w.text(peer.seen ? peer.version : "");
    w.text("\",\"wifi\":\"");
    w.text(peer.seen ? domeLinkWifiWord(peer.wifi) : "");
    w.text("\",\"address\":\"");
    if (peer.addressKnown) {
        for (int shift = 24; shift >= 0; shift -= 8) {
            w.number((peer.address >> shift) & 0xFFu);
            if (shift > 0) {
                w.text(".");
            }
        }
    }
    // Each age -1 while there is nothing to be old.
    w.text("\",\"address_age_ms\":");
    if (peer.addressKnown) {
        w.number(peer.addressAgeMs);
    } else {
        w.text("-1");
    }
    w.text(",\"wifiShare\":\"");
    w.text(share.word != nullptr ? share.word : "idle");
    w.text("\",\"wifi_share_age_ms\":");
    if (share.hasAge) {
        w.number(share.ageMs);
    } else {
        w.text("-1");
    }
    w.text("}");
    if (!w.fits) {
        out[0] = '\0';
        return 0;
    }
    return w.used;
}

bool formatStatusJson(char* buffer, size_t bufferSize, const StatusJsonInputs& in) {
    if (buffer == nullptr || bufferSize == 0) {
        return false;
    }

    // The lit wires, keyed by Output id, in the one shape the aux-LED endpoints
    // answer with too (include/api_aux_led.h). A droid with no light writes {}.
    char litWiresJson[LIT_WIRES_JSON_MAX] = {};
    if (!formatLitWiresJson(litWiresJson, sizeof(litWiresJson), in.litWires, in.litWireCount, nullptr)) {
        // Cannot happen while LIT_WIRES_JSON_MAX is derived from the entry
        // bound, and answered like every other overflow if it ever does, so
        // no caller sends a buffer this function never wrote.
        snprintf(buffer, bufferSize, "%s", kStatusOverflowBody);
        return false;
    }

    // Admission evidence, read from the project-owned counters the serving
    // backend writes (include/web_admission.h). The JSON field names below are
    // a comparability contract with the recorded baseline and the load
    // harness, not a description of which implementation produced them --
    // which is why they are unchanged by the cutover that removed the other
    // implementation.
    const uint32_t acceptRejectHeap = g_webAcceptRejectHeap;
    const uint32_t acceptRejectRate = g_webAcceptRejectRate;
    const uint32_t acceptRejectLastMs = g_webAcceptRejectLastMs;
    const int inflightRequests = g_webInflightRequests;
    const int inflightRequestsPeak = g_webInflightRequestsPeak;
    const uint32_t refusedInflightCap = g_webRefusedInflightCap;
    const uint32_t refusedHeapFloor = g_webRefusedHeapFloor;
    const uint32_t refusedHeapFloorDiag = g_webRefusedHeapFloorDiag;

    // The Dome Bearing's number, or null: an unknown bearing has none (#445).
    char domeBearingDeg[DOME_BEARING_DEG_TEXT_MAX] = {};
    domeBearingFormatDeg(in.domeBearing, domeBearingDeg, sizeof(domeBearingDeg));

    // Build the fixed system-health fields first.
    int written = snprintf(
        buffer, bufferSize,
        "{\"estop\":%s,\"webControlEnabled\":%s,\"sbusSignalLost\":%s,\"sbusHwFailsafe\":%s,\"webDriveExpired\":%s,\"failsafeSource\":%d,\"driveSpeed\":%d,\"driveSteer\":%d,\"domeTargetSpeed\":%.3f,\"domeRotationSentPct\":%.1f,\"domeRotationPulseUs\":%u,\"domeEnabled\":%s,\"domeBearing\":\"%s\",\"domeBearingDeg\":%s,\"speedLimitMax\":%d,\"speedPreset\":\"%s\",\"stationary\":%s,\"failsafeCount\":%lu,\"failsafeTriggerMs\":%lu,\"failsafeZeroMs\":%lu,\"failsafeTriggerToZeroMs\":%lu,\"failsafeWatchdogMs\":%lu,\"failsafeTriggerSource\":%d,\"queueOverflowCount\":%lu,\"uptimeMs\":%lu,\"firmwareVersion\":\"%s\",\"fsVersion\":\"%s\",\"resetReason\":\"%s\",\"heapFree\":%lu,\"heapMin\":%lu,\"heapLargestBlock\":%lu,\"heapLargest8bit\":%lu,\"failedAllocs\":%lu,\"sseClients\":%u,\"sseClientsPeak\":%lu,\"tcpAcceptRejectHeap\":%lu,\"tcpAcceptRejectRate\":%lu,\"tcpAcceptRejectAgeMs\":%ld,\"acceptGuardLastUs\":%lu,\"acceptGuardMaxUs\":%lu,\"acceptRejectLargestBlock\":%lu,\"acceptMinLargestBlockSeen\":%ld,\"inflightRequests\":%d,\"inflightRequestsPeak\":%d,\"refusedInflightCap\":%lu,\"refusedSseCap\":%lu,\"sseEvicted\":%lu,\"sseEvictAgeMs\":%ld,\"refusedHeapFloor\":%lu,\"refusedHeapFloorDiag\":%lu,\"busyRecoveryPagesServed\":%lu,\"otaActive\":%s,\"otaProgress\":%u,\"otaLastError\":\"%s\",\"wifiRssi\":%ld,\"wifiConnected\":%s,\"wifiClientConnected\":%s,\"littleFsReady\":%s,\"sleepMode\":%s,\"sleepSinceMs\":%lu,\"activeMood\":%u,\"lights\":%s",
        in.diag.estop ? "true" : "false", in.webControlEnabled ? "true" : "false",
        in.diag.sbusSignalLost ? "true" : "false", in.diag.sbusHwFailsafe ? "true" : "false",
        in.diag.webDriveExpired ? "true" : "false", (int)in.diag.failsafeSource, in.driveSpeed, in.driveSteer,
        // What Dome Rotation sent, after the speed limit, beside what was asked
        // for. One decimal is exact for the share: a Dome ESC's pulse moves in
        // whole us over a half-range of at most 1,000 us (the pulse Settings'
        // bounds, static_assert above), so the smallest turn that goes out -
        // one us past neutral, or one past Smallest turn - is 0.1 % and never
        // prints as 0.0 (include/dome_math.h).
        (double)in.domeTargetSpeed, (double)(in.domeRotationSentShare * 100.0f),
        (unsigned)in.domeRotationPulseUs, in.enableDome ? "true" : "false",
        domeBearingStateWord(in.domeBearing), domeBearingDeg,
        in.speedLimitMax, speedPresetIdToString(in.speedPresetActive), in.stationary ? "true" : "false",
        (unsigned long)in.diag.failsafeTriggerCount, (unsigned long)in.diag.failsafeLastTriggerMs, (unsigned long)in.diag.failsafeLastZeroOutputMs, (unsigned long)in.diag.failsafeLastTriggerToZeroMs,
        (unsigned long)in.diag.failsafeLastWatchdogMs, (int)in.diag.failsafeLastTriggerSource,
        // Every non-blocking enqueue that found its queue full, from any task
        // (logQueueDrop(), src/queue_drop_tracker.cpp). Published beside the
        // failsafe counters because it is the other half of "was Core 1
        // degraded across this run" - read here rather than only from a
        // profiler build, which is the build that measurement forbids.
        (unsigned long)in.queueOverflowCount,
        in.uptimeMs, in.firmwareVersion, in.fsVersion,
        in.resetReason,
        in.heapFree, in.heapMin, (unsigned long)in.heapLargestBlock,
        // The Buffer Reading, the figure every admission guard judges by.
        // heapLargestBlock above is the Internal Data Heap's largest block;
        // on the ESP32-P4 this one counts PSRAM and can be megabytes larger.
        // Both are emitted so the divergence itself is observable.
        (unsigned long)in.heapLargest8bit,
        // Failed allocations since boot, from the always-compiled tracker
        // (include/failed_alloc_tracker.h). ADR 0017's heap rule wants this
        // flat across a load wave, and wants it on a production image - the
        // one build /api/profiler, which reports the same counter, is absent
        // from.
        (unsigned long)in.failedAllocs,
        // Open event streams; the client cap keys on this, so stuck or leaked
        // entries become visible instead of silently denying new streams.
        in.sseClients, (unsigned long)g_webSseClientsPeak,
        (unsigned long)acceptRejectHeap, (unsigned long)acceptRejectRate,
        // The ages and the smallest block below go out as a 32-bit signed
        // value, as they always have on both chips (a 32-bit `long`). The
        // cast says so, so a host build writes the same digits the droid
        // does and the native worst-case test measures the real width.
        acceptRejectLastMs == 0 ? -1L
                                : (long)(int32_t)((uint32_t)in.uptimeMs - acceptRejectLastMs),
        // Cost of the connection guard itself. Kept always-on rather than
        // measured once: whether the guard is affordable on a stack that
        // services every connection from one task is a standing property, not
        // a one-off result.
        (unsigned long)g_webAcceptGuardLastUs, (unsigned long)g_webAcceptGuardMaxUs,
        // Depth evidence for the floor. The resting largest-block reading in
        // this same payload is by definition never the one that caused a
        // refusal, so a bare refusal count cannot say how far the floor was
        // crossed -- and crossing depth is what the out-of-scope rule demands
        // before any floor is argued about. Both are Buffer Readings, like
        // heapLargest8bit (include/heap_reading.h).
        (unsigned long)g_webAcceptRejectLargestBlock,
        g_webAcceptMinLargestBlockSeen == UINT32_MAX
            ? -1L
            : (long)(int32_t)g_webAcceptMinLargestBlockSeen,
        // Live + peak inflight depth and refusal counts by the same broad
        // classes the admission layer gates on -- current/peak/refused
        // evidence needed before any cap, floor, or weight is retuned.
        inflightRequests, inflightRequestsPeak,
        (unsigned long)refusedInflightCap, (unsigned long)g_webRefusedSseCap,
        // Stalled-client evictions. Rare by design, which is exactly why they
        // are published: a run that never trips the deadline is otherwise
        // indistinguishable from one where the guard silently stopped working.
        // The age separates a boot-time blip from an ongoing problem.
        (unsigned long)g_webSseEvicted,
        g_webSseEvictLastMs == 0 ? -1L
                                 : (long)(int32_t)((uint32_t)in.uptimeMs - g_webSseEvictLastMs),
        (unsigned long)refusedHeapFloor, (unsigned long)refusedHeapFloorDiag,
        (unsigned long)g_webBusyRecoveryPagesServed,
        in.otaActive ? "true" : "false", (unsigned)in.otaProgressPct, in.otaLastError, in.wifiRssi,
        in.wifiConnected ? "true" : "false",
        in.wifiClientConnected ? "true" : "false", in.littleFsReady ? "true" : "false",
        in.sleepMode ? "true" : "false", (unsigned long)in.sleepSinceMs, (unsigned)in.activeMood,
        litWiresJson);

    // Connection lifetime. httpRequestsServed against httpSocketsAccepted is
    // the measurement: their ratio is requests per connection, which is what
    // "does this stack reuse connections" actually means (ADR 0023).
    // httpSocketsOpenPeak is the other half -- reuse is only affordable if
    // occupancy stays inside max_open_sockets.
    //
    // responseMaxMs is the reading the response-phase deadline is calibrated
    // against: the longest response phase seen this boot. It is published on
    // every run rather than measured once, because "does the deadline still
    // clear the slowest legitimate response" is a standing property of the
    // system, not a past result (ADR 0024). responseDeadlineAgeMs follows
    // sseEvictAgeMs: -1 until one has fired.
    //
    // sendRetriesMemory is the one to watch: it counts writes that had to wait
    // because the stack could not allocate a segment, which is the condition
    // that used to abandon a response mid-body and hand the browser a
    // well-formed but truncated file (prior async backend failure mode). It is
    // now retried rather than fatal, so the failure is invisible from the
    // outside -- this counter is the only place the pressure still shows.
    if (written > 0 && written < (int)bufferSize - 1) {
        const uint32_t responseDeadlineLastMs = g_webResponseDeadlineLastMs;
        const long responseDeadlineAgeMs =
            g_webResponseDeadlineClosures == 0 ? -1L
                                        : (long)(int32_t)((uint32_t)millis() - responseDeadlineLastMs);
        const int extra =
            snprintf(buffer + written, bufferSize - (size_t)written,
                     ",\"httpSocketsAccepted\":%lu,\"httpSocketsOpen\":%d,"
                     "\"httpSocketsOpenPeak\":%d,\"httpSocketsUntracked\":%lu,"
                     "\"httpRequestsServed\":%lu,\"responseDeadlineClosures\":%lu,"
                     "\"responseDeadlineAgeMs\":%ld,\"responseLastMs\":%lu,"
                     "\"responseMaxMs\":%lu,\"sendRetriesWindow\":%lu,"
                     "\"sendRetriesMemory\":%lu,\"sendRetryMaxMs\":%lu",
                     (unsigned long)g_webSocketsAccepted, (int)g_webSocketsOpen,
                     (int)g_webSocketsOpenPeak, (unsigned long)g_webSocketsUntracked,
                     (unsigned long)g_webRequestsServed,
                     (unsigned long)g_webResponseDeadlineClosures, responseDeadlineAgeMs,
                     (unsigned long)g_webResponseLastMs, (unsigned long)g_webResponseMaxMs,
                     (unsigned long)g_webSendRetriesWindow,
                     (unsigned long)g_webSendRetriesMemory,
                     (unsigned long)g_webSendRetryMaxMs);
        if (extra > 0) {
            // Truncation leaves written past the buffer, which the bound check
            // below reads as a failed build -- the same way the fixed section
            // above reports its own overflow.
            written += extra;
        }
    }

    // The Sequence run the droid last recorded (#451): its name, whether it is
    // still under way and when it began, so a page can say what is running
    // whoever started it - the Dashboard, the Sequences page or an RC Channel.
    // null until a run has been recorded since boot. The start time is what
    // tells two runs of one Sequence apart. A name is copied with anything
    // that would break the string replaced: POST /api/seq/test takes any name
    // that opens with DM:, and the record keeps what it was given.
    if (written > 0 && written < (int)bufferSize - 1) {
        int extra = 0;
        if (!in.seqRun.valid) {
            extra = snprintf(buffer + written, bufferSize - (size_t)written, ",\"seqRun\":null");
        } else {
            char name[sizeof(in.seqRun.name)] = {};
            for (size_t i = 0; i + 1 < sizeof(name) && in.seqRun.name[i] != '\0'; ++i) {
                const char c = in.seqRun.name[i];
                name[i] = (c == '"' || c == '\\' || (unsigned char)c < 0x20) ? '?' : c;
            }
            extra = snprintf(buffer + written, bufferSize - (size_t)written,
                             ",\"seqRun\":{\"name\":\"%s\",\"running\":%s,\"startMs\":%lu}", name,
                             in.seqRun.running ? "true" : "false", (unsigned long)in.seqRun.startMs);
        }
        if (extra > 0) {
            // Truncation is read by the bound check below, as above.
            written += extra;
        }
    }

    // Conditionally append enabled-component keys - disabled components are absent,
    // not emitted as false placeholders (status/dashboard contract).
    bool ok = written > 0 && written < (int)bufferSize - 1;
    if (ok) {
        char* pos = buffer + written;
        size_t remaining = bufferSize - (size_t)written;
        char detail[96];

        if (in.enableArm1) {
            snprintf(detail, sizeof(detail), "Target %u us", (unsigned)in.arm1TargetUs);
            ok = appendPeripheralStatus(pos, remaining, "arm1", "ready", detail) && ok;
        }
        if (in.enableArm2) {
            snprintf(detail, sizeof(detail), "Target %u us", (unsigned)in.arm2TargetUs);
            ok = appendPeripheralStatus(pos, remaining, "arm2", "ready", detail) && ok;
        }
        if (in.enableAux1) {
            ok = appendPeripheralStatus(pos, remaining, "aux1", "ready", "Servo channel enabled") &&
                 ok;
        }
        if (in.enableAux2) {
            ok = appendPeripheralStatus(pos, remaining, "aux2", "ready", "Servo channel enabled") &&
                 ok;
        }
        if (in.enableAux3) {
            ok = appendPeripheralStatus(pos, remaining, "aux3", "ready", "Servo channel enabled") &&
                 ok;
        }
        if (in.enableDome) {
            // Stopped is a share of exactly 0: a stop sends 0, and a turn a
            // share of at least 0.1 %, its pulse one us or more past neutral
            // or past Smallest turn, so no threshold is needed (#504). The one
            // pulse off neutral with a share of 0 is a Speed limit no wider
            // than Smallest turn, where every turn stays inside the dead band
            // and the Dome page says so. The Dome page reads the same share.
            // The tokens stay `spinning` / `idle` for the readers that key on
            // them; the words a page shows are its own.
            // The detail is the sent figure in the one rule every surface
            // prints it by: the share at one decimal, exactly as
            // "domeRotationSentPct" above carries it and the Dome page prints
            // it (data/dome.js sentPercentText); then the pulse where the
            // product sends one, its unit spelt with the micro sign (U+00B5,
            // two bytes of UTF-8) as data/ spells it.
            const bool stopped = in.domeRotationSentShare == 0.0f;
            const int n = snprintf(detail, sizeof(detail), "%.1f%%",
                                   (double)(in.domeRotationSentShare * 100.0f));
            if (in.domeRotationPulseUs > 0 && n > 0 && n < (int)sizeof(detail)) {
                snprintf(detail + n, sizeof(detail) - (size_t)n, ", %u \u00b5s",
                         (unsigned)in.domeRotationPulseUs);
            }
            ok = appendPeripheralStatus(pos, remaining, "domeRotation",
                                        stopped ? "idle" : "spinning", detail) &&
                 ok;
        }
        if (in.enableRcCh1 && !(in.rcInputMode == RC_INPUT_SINGLE_SBUS && in.singleSbusUseCh2)) {
            if (const char* idle = rcReadsNothingDetail(in.rcInputMode)) {
                ok = appendPeripheralStatus(pos, remaining, "rcCh1", "standby", idle) && ok;
            } else if (in.rcInputMode == RC_INPUT_STANDARD_PWM) {
                ok = appendPeripheralStatus(pos, remaining, "rcCh1", "ready", kRcPwmDetail) && ok;
            } else if (in.lastSbus1Ms == 0) {
                ok = appendPeripheralStatus(pos, remaining, "rcCh1", "not_seen",
                                            "Drive SBUS input: no clean frame yet") &&
                     ok;
            } else if (in.diag.sbusSignalLost) {
                snprintf(detail, sizeof(detail),
                         "Drive SBUS lost, last %lu ms ago, lost frames %lu",
                         in.uptimeMs - in.lastSbus1Ms, (unsigned long)in.sbus1LostFrameCount);
                ok = appendPeripheralStatus(pos, remaining, "rcCh1", "signal_lost", detail) && ok;
            } else {
                snprintf(detail, sizeof(detail),
                         "Drive SBUS active, last %lu ms ago, lost frames %lu",
                         in.uptimeMs - in.lastSbus1Ms, (unsigned long)in.sbus1LostFrameCount);
                ok = appendPeripheralStatus(pos, remaining, "rcCh1", "active", detail) && ok;
            }
        }
        if (in.enableRcCh2) {
            if (const char* idle = rcReadsNothingDetail(in.rcInputMode)) {
                ok = appendPeripheralStatus(pos, remaining, "rcCh2", "standby", idle) && ok;
            } else if (in.rcInputMode == RC_INPUT_STANDARD_PWM) {
                ok = appendPeripheralStatus(pos, remaining, "rcCh2", "ready", kRcPwmDetail) && ok;
            } else if (in.rcInputMode == RC_INPUT_SINGLE_SBUS && !in.singleSbusUseCh2) {
                ok = appendPeripheralStatus(
                         pos, remaining, "rcCh2", "standby",
                         "Not used: the single SBUS RC Receiver is on CH1") &&
                     ok;
            } else if (in.rcInputMode == RC_INPUT_SINGLE_SBUS) {
                // The single receiver wired to CH2 is SBUS1 (operator,
                // 2026-10-09 on #389): this wire reports the drive receiver.
                if (in.lastSbus1Ms == 0) {
                    ok = appendPeripheralStatus(pos, remaining, "rcCh2", "not_seen",
                                                "Drive SBUS input: no clean frame yet") &&
                         ok;
                } else {
                    snprintf(detail, sizeof(detail), "Drive SBUS %s, last %lu ms ago, lost frames %lu",
                             in.diag.sbusSignalLost ? "lost" : "active", in.uptimeMs - in.lastSbus1Ms,
                             (unsigned long)in.sbus1LostFrameCount);
                    ok = appendPeripheralStatus(pos, remaining, "rcCh2",
                                                in.diag.sbusSignalLost ? "signal_lost" : "active",
                                                detail) &&
                         ok;
                }
            } else if (in.lastSbus2Ms == 0) {
                ok = appendPeripheralStatus(pos, remaining, "rcCh2", "not_seen",
                                            "SBUS2 input waiting for first frame") &&
                     ok;
            } else if (in.sbus2SignalLost) {
                snprintf(detail, sizeof(detail), "SBUS2 lost, last %lu ms ago, lost frames %lu",
                         in.uptimeMs - in.lastSbus2Ms, (unsigned long)in.sbus2LostFrameCount);
                ok = appendPeripheralStatus(pos, remaining, "rcCh2", "signal_lost", detail) && ok;
            } else {
                snprintf(detail, sizeof(detail), "SBUS2 active, last %lu ms ago, lost frames %lu",
                         in.uptimeMs - in.lastSbus2Ms, (unsigned long)in.sbus2LostFrameCount);
                ok = appendPeripheralStatus(pos, remaining, "rcCh2", "active", detail) && ok;
            }
        }
        // rcCh3..rcCh6: further wires of the receiver, read only in PWM mode
        // (dispatchStandardPwmInputs, src/tasks/rc_input.cpp).
        const struct {
            bool enabled;
            const char* key;
        } rcWires[] = {{in.enableRcCh3, "rcCh3"},
                       {in.enableRcCh4, "rcCh4"},
                       {in.enableRcCh5, "rcCh5"},
                       {in.enableRcCh6, "rcCh6"}};
        for (const auto& wire : rcWires) {
            if (!wire.enabled) {
                continue;
            }
            if (const char* idle = rcReadsNothingDetail(in.rcInputMode)) {
                ok = appendPeripheralStatus(pos, remaining, wire.key, "standby", idle) && ok;
                continue;
            }
            ok = (in.rcInputMode == RC_INPUT_STANDARD_PWM
                      ? appendPeripheralStatus(pos, remaining, wire.key, "ready", kRcPwmDetail)
                      : appendPeripheralStatus(pos, remaining, wire.key, "standby",
                                               kRcSbusSpareWireDetail)) &&
                 ok;
        }
        if (in.enableS1Hoverboard) {
            if (in.driveSpeed != 0 || in.driveSteer != 0) {
                snprintf(detail, sizeof(detail), "Command %d/%d", in.driveSpeed, in.driveSteer);
                ok = appendPeripheralStatus(pos, remaining, "drive", "commanding", detail) &&
                     ok;
            } else {
                ok = appendPeripheralStatus(pos, remaining, "drive", "idle",
                                            "No drive command requested") &&
                     ok;
            }
        }
        if (in.enableS2Sound) {
            const char* rxStatusText = audioRxStatusToken(in.audioRxStatus);
            const char* rxDetail = audioRxStatusDetail(in.audioRxStatus);
            // Sound saved on but off this boot has no module behind it: the
            // block names the picked module and says sound is off rather than
            // reporting a driver nobody is using as "idle" (#370).
            const SoundStatusIdentity& sound = in.sound;
            const char* state = !sound.on ? "off" : (in.audioActive ? "playing" : "idle");
            // Off, the detail is the picked name followed by the shared tail
            // (AUDIO_SOUND_OFF_STATUS_TAIL), written straight into the body
            // rather than composed into a buffer on this frame.
            const char* detailName = !sound.on ? sound.driver : "";
            const char* detailText =
                !sound.on ? AUDIO_SOUND_OFF_STATUS_TAIL
                : in.audioRxStatus == AUDIO_RX_BLOCKED_BY_DOME_UART
                    ? rxDetail
                    : (in.audioActive ? "Playback active" : "Ready, no active playback");
            int _n = snprintf(pos, remaining,
                              ",\"audio\":{\"state\":\"%s\",\"detail\":\"%s%s\",\"driver\":\"%s\",\"output\":\"%s\",\"link_ok\":%s,\"rx_status\":\"%s\",\"rx_detail\":\"%s\"}",
                              state, detailName, detailText, sound.driver, sound.on ? "on" : "off",
                              in.audioLinkOk ? "true" : "false", rxStatusText, rxDetail);
            if (_n > 0 && _n < (int)remaining) {
                pos += _n;
                remaining -= (size_t)_n;
            } else {
                ok = false;
            }
        }
        if (in.enableS3DomeCtrl) {
            const char* transportLabel = domeTransportLabel(in.domeActiveTransport);
            if (in.domeLastSeenMs == 0) {
                snprintf(detail, sizeof(detail),
                         "Heartbeat tx %lu, no protoR2link heartbeat seen yet (transport %s)",
                         (unsigned long)in.bodyHbTx, transportLabel);
                ok = appendPeripheralStatus(pos, remaining, "protoR2link", "not_seen", detail) && ok;
            } else if ((in.uptimeMs - in.domeLastSeenMs) < 5000UL) {
                snprintf(detail, sizeof(detail),
                         "Heartbeat rx %lu / tx %lu, last %lu ms ago (transport %s)",
                         (unsigned long)in.domeHbRx, (unsigned long)in.bodyHbTx,
                         in.uptimeMs - in.domeLastSeenMs, transportLabel);
                ok =
                    appendPeripheralStatus(pos, remaining, "protoR2link", "connected", detail) && ok;
            } else {
                snprintf(detail, sizeof(detail),
                         "Heartbeat rx %lu / tx %lu, last %lu ms ago (transport %s)",
                         (unsigned long)in.domeHbRx, (unsigned long)in.bodyHbTx,
                         in.uptimeMs - in.domeLastSeenMs, transportLabel);
                ok = appendPeripheralStatus(pos, remaining, "protoR2link", "lost", detail) && ok;
            }
        }

        // Top-level dome_link block - always present for external tooling,
        // regardless of whether the protoR2link component is enabled.
        // three states: connected (hb seen < 5s), lost (was seen, now > 5s), not_seen (never).
        {
            const char* dlState;
            const char* dlTransport = domeTransportLabel(in.domeActiveTransport);
            const char* dlUartOwner = "none";
            int32_t lastRxMs = -1;
            char dlDetail[96];
            switch (in.domeUartOwner) {
                case DOME_UART_DOME:
                    dlUartOwner = "dome";
                    break;
                case DOME_UART_AUDIO:
                    dlUartOwner = "audio";
                    break;
                case DOME_UART_NONE:
                default:
                    break;
            }
            if (!in.enableS3DomeCtrl) {
                dlState = "disabled";
                dlTransport = "none";
            } else if (in.domeLastSeenMs == 0) {
                dlState = "not_seen";
            } else if ((in.uptimeMs - in.domeLastSeenMs) < 5000UL) {
                dlState = "connected";
                lastRxMs = (int32_t)(in.uptimeMs - in.domeLastSeenMs);
            } else {
                dlState = "lost";
                lastRxMs = (int32_t)(in.uptimeMs - in.domeLastSeenMs);
            }
            snprintf(dlDetail, sizeof(dlDetail), "transport=%s, uart_owned=%s", dlTransport,
                     in.domeUartOwner == DOME_UART_DOME ? "true" : "false");
            // Left open: the dome peer's keys follow in this same buffer,
            // with the closing brace (#639). 384 B holds either chunk at its
            // widest (STATUS_JSON_DOME_PEER_MAX).
            char dlBuf[384];
            static_assert(sizeof(dlBuf) >= STATUS_JSON_DOME_PEER_MAX, "dlBuf holds the dome peer's keys");
            snprintf(dlBuf, sizeof(dlBuf),
                     ",\"dome_link\":{\"state\":\"%s\",\"transport\":\"%s\",\"detail\":\"%s\",\"hb_tx\":%lu,\"hb_rx\":%lu"
                     ",\"rx_overflow\":%lu,\"rx_unknown\":%lu,\"last_rx_ms\":%ld,\"uart_owner\":\"%s\",\"uart_owned_by_dome\":%s",
                     dlState, dlTransport, dlDetail, (unsigned long)in.bodyHbTx,
                     (unsigned long)in.domeHbRx, (unsigned long)in.domeRxOverflowCount,
                     (unsigned long)in.domeRxUnknownCount, (long)lastRxMs, dlUartOwner,
                     in.domeUartOwner == DOME_UART_DOME ? "true" : "false");
            ok = appendJsonChunk(pos, remaining, dlBuf) && ok;
            ok = formatDomePeerStatus(dlBuf, sizeof(dlBuf), in.domePeer, in.domeWifiShare) > 0 && ok;
            ok = appendJsonChunk(pos, remaining, dlBuf) && ok;
        }

        // The drive backend's own feedback. The RobotState fields it is read
        // from are no longer named for one controller, but the published key
        // still is: "hoverboard" has a consumer (data/drive.js
        // renderHoverboard) and a documented contract (docs/api.md), so
        // renaming it is an API change with its own callers to move and not a
        // field rename (#346, #304).
        //
        // The object is closed in its own chunk: fbBuf's widest is 124 B of
        // its 128, so the kill switch keys (#545) take a chunk of their own,
        // written only for a backend that reports a kill switch.
        if (in.fbValid) {
            char fbBuf[128];
            snprintf(fbBuf, sizeof(fbBuf),
                     ",\"hoverboard\":{\"batteryV\":%.2f,\"boardTempC\":%.1f"
                     ",\"speedR\":%d,\"speedL\":%d"
                     ",\"currentL\":%.2f,\"currentR\":%.2f",
                     (double)(in.fbBatteryRaw / 100.0f), (double)(in.fbBoardTempRaw / 10.0f),
                     (int)in.fbSpeedR, (int)in.fbSpeedL, (double)(in.fbCurrentL / 100.0f),
                     (double)(in.fbCurrentR / 100.0f));
            ok = appendJsonChunk(pos, remaining, fbBuf) && ok;
            if (in.fbKillReported) {
                ok = appendJsonChunk(pos, remaining,
                                     in.fbKillL ? ",\"killSwitchL\":true" : ",\"killSwitchL\":false") &&
                     ok;
                ok = appendJsonChunk(pos, remaining,
                                     in.fbKillR ? ",\"killSwitchR\":true" : ",\"killSwitchR\":false") &&
                     ok;
            }
            ok = appendJsonChunk(pos, remaining, "}") && ok;
        }

        // The Foot Drive this boot runs (#545), so a page reads whether it
        // reports readings, and its name, from the bound backend rather than
        // from the family's capability word: the Flipsky Mini V6 MK5 reports
        // over VESC UART and not over R/C PWM. Present whether or not the Foot
        // Drive is switched on; the "drive" key above says that.
        // Written in pieces rather than through a buffer, so it adds nothing
        // to the stack frame this runs in (httpd and WebEvents).
        if (in.footDriveName != nullptr && in.footDriveProtocol != nullptr) {
            ok = appendJsonChunk(pos, remaining, ",\"footDrive\":{\"name\":\"") && ok;
            ok = appendJsonChunk(pos, remaining, in.footDriveName) && ok;
            ok = appendJsonChunk(pos, remaining, "\",\"protocol\":\"") && ok;
            ok = appendJsonChunk(pos, remaining, in.footDriveProtocol) && ok;
            ok = appendJsonChunk(pos, remaining,
                                 in.footDriveReportsFeedback ? "\",\"reportsFeedback\":true"
                                                             : "\",\"reportsFeedback\":false") &&
                 ok;
            // Why a VESC UART Foot Drive is or is not driving (#555), so a
            // page can say it rather than "no answer".
            if (in.footDriveLink != nullptr) {
                ok = appendJsonChunk(pos, remaining, ",\"link\":\"") && ok;
                ok = appendJsonChunk(pos, remaining, in.footDriveLink) && ok;
                ok = appendJsonChunk(pos, remaining, "\"") && ok;
            }
            ok = appendJsonChunk(pos, remaining, "}") && ok;
        }

#if PA_CAP_HOSTED_WIFI
        // ESP-Hosted C6 link supervisor state (#189). Board Capability
        // Gate, not runtime config -- absent entirely on boards with no
        // Hosted backend rather than emitted with placeholder values.
        //
        // Formatted in five chunks through one 256 B buffer, each chunk's
        // worst case under it (the largest is 207 B; STATUS_JSON_HOSTED_LINK_MAX
        // in include/status_json.h carries the arithmetic): this runs on the
        // httpd task and the WebEvents task, and one buffer sized for the
        // whole object would grow both stack frames. A chunk over the buffer
        // would be cut short by snprintf and appended as broken JSON, so a
        // key added here goes into a chunk with room for its widest value.
        {
            const HostedLinkStatusSnapshot& hl = in.hostedLink;
            char hlBuf[256];
            snprintf(hlBuf, sizeof(hlBuf),
                     ",\"hostedLink\":{\"phase\":\"%s\",\"terminal\":%s,"
                     "\"transportFailureCount\":%u,\"transportUpEventCount\":%u,"
                     "\"attemptCount\":%u,\"totalAttemptCount\":%u,\"recoveredCount\":%u",
                     hostedLinkPhaseName(hl.phase),
                     hl.phase == HostedLinkPhase::Degraded ? "true" : "false",
                     hl.transportFailureEventCount, hl.transportUpEventCount, hl.attemptCount,
                     hl.totalAttemptCount, hl.recoveredCount);
            ok = appendJsonChunk(pos, remaining, hlBuf) && ok;

            snprintf(hlBuf, sizeof(hlBuf),
                     ",\"lastFailureAtMs\":%lu,\"lastAttemptAtMs\":%lu,\"degradedAtMs\":%lu",
                     (unsigned long)hl.lastFailureAtMs, (unsigned long)hl.lastAttemptAtMs,
                     (unsigned long)hl.degradedAtMs);
            ok = appendJsonChunk(pos, remaining, hlBuf) && ok;

            // The liveness watch (#471).
            snprintf(hlBuf, sizeof(hlBuf),
                     ",\"livenessSource\":\"%s\",\"livenessMissCount\":%u,"
                     "\"heartbeatCount\":%u,\"lastHeartbeatNumber\":%lu,\"livenessAgeMs\":%ld",
                     hostedLinkLivenessSourceName(hl.livenessSource), hl.livenessMissCount,
                     hl.heartbeatCount, (unsigned long)hl.lastHeartbeatNumber,
                     (long)hl.livenessAgeMs);
            ok = appendJsonChunk(pos, remaining, hlBuf) && ok;

            // The last attempt's verdict inputs (#471), null where that
            // attempt did not produce one: every key before the first
            // attempt, the refusal unless the re-init was refused, and the
            // three liveness results when the C6 was not asked. A string
            // value is quoted and null is not, so the quote is an argument.
            const HostedLinkLastAttempt& la = hl.lastAttempt;
            const bool attempted = la.init != HostedLinkInitOutcome::None;
            const bool refused = attempted && la.refusal != nullptr;
            snprintf(hlBuf, sizeof(hlBuf),
                     ",\"lastAttemptInit\":%s%s%s,\"lastAttemptRefusal\":%s%s%s",
                     attempted ? "\"" : "",
                     attempted ? hostedLinkInitOutcomeName(la.init) : "null",
                     attempted ? "\"" : "", refused ? "\"" : "", refused ? la.refusal : "null",
                     refused ? "\"" : "");
            ok = appendJsonChunk(pos, remaining, hlBuf) && ok;

            if (attempted && la.livenessAsked) {
                snprintf(hlBuf, sizeof(hlBuf),
                         ",\"lastAttemptHeartbeatConfig\":%ld,\"lastAttemptWifiGetMode\":%ld,"
                         "\"lastAttemptHeartbeatSeen\":%s}",
                         (long)la.heartbeatConfigResult, (long)la.wifiGetModeResult,
                         la.heartbeatSeen ? "true" : "false");
            } else {
                snprintf(hlBuf, sizeof(hlBuf),
                         ",\"lastAttemptHeartbeatConfig\":null,\"lastAttemptWifiGetMode\":null,"
                         "\"lastAttemptHeartbeatSeen\":null}");
            }
            ok = appendJsonChunk(pos, remaining, hlBuf) && ok;
        }
#endif

        ok = appendJsonChunk(pos, remaining, "}") && ok;
    }

    if (!ok) {
        snprintf(buffer, bufferSize, "%s", kStatusOverflowBody);
        return false;
    }
    return true;
}
