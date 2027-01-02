// =============================================================================
// include/status_json.h
//
// The /api/status document, which the WebEvents "status" event also carries.
// Split the ADR 0036 way: buildStatusJson() (src/web/web_server.cpp) captures
// the droid's state into a StatusJsonInputs and formatStatusJson()
// (src/web/status_json.cpp) writes the document from it. The format half holds
// no device dependency, so the native suite builds the real document and can
// ask whether its worst case fits the buffer both senders hold (#428).
//
// The web admission and response-deadline counters are not captured: the
// format reads those project-owned globals itself (include/web_admission.h,
// include/web_response_deadline.h, include/web_event_stream.h), as it always
// has.
// =============================================================================
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "api_aux_led.h"  // LitWireReading
#include "audio_rx_status.h"
#include "audio_sound_member.h"  // SoundStatusIdentity
#include "board_outputs.h"
#include "config.h"
#include "dome_bearing.h"  // DomeBearingReading - the Dome Bearing's two keys
#include "dome_link_transport.h"
#include "dome_peer.h"        // DomePeerView - what dome_link says the dome is
#include "dome_wifi_share.h"  // DomeWifiShareView - dome_link.wifiShare
#include "drive_speed_preset.h"
#include "robot_state.h"  // FailsafeDiagnostics, RcInputMode, DomeUartOwner
#include "sequence_run_evidence.h"  // SeqRunState - the "seqRun" key

#if PA_CAP_HOSTED_WIFI
#include "hosted_link_status.h"
#endif

// STATUS_VERSION_STAMP_MAX, the longest version stamp.
#include "version_stamp.h"

// What buildStatusJson() reads from RobotState, the config cache and the
// platform, in one pass, before a byte of the document is written.
struct StatusJsonInputs {
    FailsafeDiagnostics diag;
    bool webControlEnabled;
    bool sbus2SignalLost;
    int driveSpeed;
    int driveSteer;
    float domeTargetSpeed;
    // What the Dome Rotation backend last put on the wire (RobotState zone 4):
    // "domeRotationSentPct" and "domeRotationPulseUs", and the domeRotation
    // entry's state and detail.
    float domeRotationSentShare;
    uint16_t domeRotationPulseUs;
    bool enableDome;
    DomeBearingReading domeBearing;  // "domeBearing" and "domeBearingDeg", null when unknown
    int speedLimitMax;
    SpeedPresetId speedPresetActive;
    bool stationary;
    unsigned long uptimeMs;
    unsigned long heapFree;
    unsigned long heapMin;
    uint32_t heapLargestBlock;
    uint32_t heapLargest8bit;
    uint32_t failedAllocs;
    unsigned sseClients;
    const char* firmwareVersion;
    const char* fsVersion;
    const char* resetReason;
    bool otaActive;
    uint8_t otaProgressPct;
    char otaLastError[64];
    long wifiRssi;
    bool wifiConnected;
    bool wifiClientConnected;
    bool littleFsReady;
    bool enableArm1, enableArm2, enableAux1, enableAux2, enableAux3;
    bool enableRcCh1, enableRcCh2, enableRcCh3, enableRcCh4, enableRcCh5, enableRcCh6;
    bool enableS1Hoverboard, enableS2Sound, enableS3DomeCtrl;
    bool audioActive;
    bool audioLinkOk;
    AudioRxStatus audioRxStatus;
    SoundStatusIdentity sound;
    bool sleepMode;
    uint8_t activeMood;
    uint32_t sleepSinceMs;
    LitWireReading litWires[BOARD_OUTPUT_LIGHT_CAPABLE_COUNT];
    size_t litWireCount;
    RcInputMode rcInputMode;
    bool singleSbusUseCh2;
    uint16_t arm1TargetUs;
    uint16_t arm2TargetUs;
    uint32_t lastSbus1Ms;
    uint32_t lastSbus2Ms;
    uint32_t sbus1LostFrameCount;
    uint32_t sbus2LostFrameCount;
    uint32_t queueOverflowCount;
    uint32_t domeHbRx;
    uint32_t bodyHbTx;
    uint32_t domeLastSeenMs;
    uint32_t domeRxOverflowCount;
    uint32_t domeRxUnknownCount;
    DomeLinkTransport domeActiveTransport;
    DomeUartOwner domeUartOwner;
    // What the dome says it is and where it can be reached, and the WiFi
    // share's outcome, from DomeLinkTask's snapshot (include/dome_link.h).
    DomePeerView domePeer;
    DomeWifiShareView domeWifiShare;
    int16_t fbBatteryRaw;
    int16_t fbBoardTempRaw;
    int16_t fbSpeedR;
    int16_t fbSpeedL;
    int16_t fbCurrentL;
    int16_t fbCurrentR;
    bool fbKillReported;
    bool fbKillL;
    bool fbKillR;
    bool fbValid;
    // The Foot Drive DriveTask was bound to at boot (include/drive_foot_member.h,
    // #545): its product name, the protocol its backend speaks and whether
    // that backend reports readings. Read from the bound row, never from the
    // saved Setting or the family's capability word, because the Flipsky Mini
    // V6 MK5 reports over VESC UART and not over R/C PWM. footDriveName
    // nullptr leaves the "footDrive" key out. Registry and profile strings,
    // which carry no character JSON would have to escape.
    const char* footDriveName;
    const char* footDriveProtocol;
    bool footDriveReportsFeedback;
    // The bound backend's link word (DriveBackend::linkWord(), #555), or
    // nullptr for a backend that keeps none, which leaves "link" out of the
    // footDrive object. A fixed lowercase word, nothing to escape.
    const char* footDriveLink;
    SeqRunState seqRun;  // "seqRun": the Sequence run the droid last recorded, or null (#451)
#if PA_CAP_HOSTED_WIFI
    HostedLinkStatusSnapshot hostedLink;
#endif
};

// The heap part of that capture: heapFree, heapMin and heapLargestBlock are the
// Internal Data Heap, heapLargest8bit is the Buffer Reading
// (include/heap_reading.h). buildStatusJson() calls it; it is defined beside
// the format rather than in src/web/web_server.cpp so the native suite can
// prove which reading each key publishes.
void captureStatusHeapReadings(StatusJsonInputs* in);

// The buffer both senders build the document in: GET /api/status in the web
// request scratch (include/web_request_scratch.h) and the WebEvents "status"
// event in that task's own body buffer (src/web/web_server.cpp).
//
// Sized to the document's worst case - every component on and every value at
// its longest, 4,153 B plus its terminator on artoo-esp32, which
// test/test_native/test_status_json measures - rounded up to 4,160, and then
// 64 B more for the Dome Bearing's two keys (#445): 48 B at their widest,
// `,"domeBearing":"believed","domeBearingDeg":359.9`, which puts the worst
// case at 4,201 B. That figure is added, not measured: the suites were paused
// when it moved (#464), and the test above is what measures it again. The 3,072 B
// it replaces held a fresh-boot droid with every component on (about 3,176 B)
// only as an overflow answer (#381, #428). A board with ESP-Hosted also carries
// the hostedLink object, sized below; the native build cannot measure it, so
// it is added rather than measured.
//
// #451 added the run's key, 96 B more: at its widest, a 31-character name
// and the longest start time, it is
// `,"seqRun":{"name":"<31>","running":false,"startMs":4294967295}`, 89 B,
// rounded up to keep the buffer a multiple of 32. Added, not measured, for the
// same reason as the Dome Bearing's; the worst case in the test above now
// includes it.
//
// #504 renamed the dome's peripheral key `domeEsc` to `domeRotation`: 5 B more,
// which the 4,320 B holds (4,201 + 89 + 5 = 4,295 B). Added, not measured, for
// the same reason.
//
// #504 then added what Dome Rotation sent, 63 B at its widest: the two keys
// `,"domeRotationSentPct":-100.0,"domeRotationPulseUs":65535` (29 + 28 B, the
// pulse at its type's bound rather than the 2,000 us its range allows), and
// the domeRotation entry's detail growing from "Target -100%" to
// "-100.0%, 65535 <micro sign>s" (12 to 18 B: the micro sign is two bytes of
// UTF-8). 4,295 + 63 = 4,358 B, past 4,352, so the buffer steps two multiples
// of 32 to 4,384 B. test_native/test_status_json sweeps that widest case.
//
// #545 added the Foot Drive the droid booted on and each foot's kill switch,
// 149 B at their widest: `,"killSwitchL":false,"killSwitchR":false` (40 B)
// inside the "hoverboard" block, and
// `,"footDrive":{"name":"<name>","protocol":"<protocol>","reportsFeedback":false}`,
// 62 B plus the longest Foot Drive name in the registry (27, "Hoverboard,
// hacked firmware") and a protocol no longer than the longest Foot Drive
// row's (20; the profiles' own are shorter). Added to the 4,358 above that
// is 4,507 B, past 4,384, so the buffer steps to 4,544 B. The native sweep in
// test_native/test_status_json, which carries that widest case, measured
// 4,428 B on 2026-12-06 (it builds no hostedLink and its other inputs are
// not every term above at once).
//
// #555 added the VESC UART link's word to the footDrive object,
// `,"link":"refused_many_ids"` at its widest, 26 B. 4,507 + 26 = 4,533 B,
// which the 4,544 B holds, so the buffer stays. The same native sweep, now
// carrying the longest link word, measured 4,454 B on 2026-12-06.
//
// #639 added what the dome says it is to dome_link, 209 B at their widest
// (STATUS_JSON_DOME_PEER_MAX below: 210 B, its closing brace moved from the
// chunk before). 4,533 + 209 = 4,742 B, past 4,544, so the buffer steps to
// 4,768 B. Added, not measured; the native sweep in
// test_native/test_status_json now carries the widest dome peer.
//
// The hostedLink object (#189, #471) is 620 B at its widest: every count and
// time at 4294967295, livenessAgeMs at 2147483647, both esp_err_t results at
// -2147483648, and the longest words ("attempting", "false", "heartbeat",
// "refused", "small allocations"). src/web/status_json.cpp formats it in five
// chunks of at most 207 + 84 + 148 + 69 + 112 B. 20 B of margin rounds it to
// 640, which keeps the buffer a multiple of 32. The 255 it replaces was the
// old single chunk's buffer, not its worst case: that chunk alone reached
// 292 B with every count at its maximum.
#if PA_CAP_HOSTED_WIFI
constexpr size_t STATUS_JSON_HOSTED_LINK_MAX = 640;
#else
constexpr size_t STATUS_JSON_HOSTED_LINK_MAX = 0;
#endif
constexpr size_t STATUS_JSON_BUFFER_BYTES = 4768 + STATUS_JSON_HOSTED_LINK_MAX;

// The dome peer's keys at the end of dome_link (#639), written by
// formatDomePeerStatus() into a chunk of this size. At their widest:
// `,"firmware":"protor2astropixels","serves_sections":false`, a 20-character
// version, `,"wifi":"auth"`, a full address and its age, and the share's word
// and age, then the object's closing brace.
constexpr size_t STATUS_JSON_DOME_PEER_MAX = 224;

// The dome peer's keys and dome_link's closing brace into out; their length,
// or 0 when they do not fit. firmware is left out while no heartbeat was seen;
// version, wifi and address are "" while the dome sent none, and each age is
// -1 while there is nothing to be old.
size_t formatDomePeerStatus(char* out, size_t outSize, const DomePeerView& peer, const DomeWifiShareView& share);

// Writes the status document into buffer. False when it did not fit, and then
// buffer holds {"ok":false,"error":"status payload overflow"} instead - the
// answer both senders have always given for an overflow.
bool formatStatusJson(char* buffer, size_t bufferSize, const StatusJsonInputs& in);
