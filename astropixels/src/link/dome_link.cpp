// =============================================================================
// astropixels/src/link/dome_link.cpp
//
// protoR2link on the device (dome_link.h).
// =============================================================================

#include "dome_link.h"

#include <Arduino.h>
#include <HardwareSerial.h>
#include <atomic>
#include <fcntl.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <lwip/sockets.h>
#include <string.h>

#include "../dome_board.h"
#include "../net/dome_net.h"
#include "board_lane_wire.h"
#include "line_reader.h"
#include "logging.h"
#include "wifi_share.h"

#ifndef PA_FIRMWARE_VERSION
#define PA_FIRMWARE_VERSION "v0.0.0-dev"
#endif

static const char* TAG = "DomeLink";

namespace {

// Not measured yet. On this stack: the step, a heartbeat line and a network
// view (about 300 B of locals), one line's hand-off to its row, lwIP's
// recvfrom() and sendto(), HardwareSerial reads and writes, and the log's
// out-of-line call. The dome's health slice (#640, 1d1) reports the free stack
// of every dome task, this one included, and this figure is to be set from it.
constexpr uint32_t kDomeLinkTaskStackBytes = 4096;
// The body's own link pass: a #PAHB is answered in the pass after it arrives.
constexpr uint32_t kDomeLinkTickMs = 10;
// Above the network task and the event stream: the answer to a #PAHB has to
// reach the body inside its 150 ms probe window.
constexpr UBaseType_t kDomeLinkTaskPriority = 2;
// Bytes read from each stream in one pass, far above what 9600 baud brings
// in 10 ms, and what USB at 115200 does: a flood cannot hold the pass.
constexpr int kDomeStreamBytesPerPass = 256;
// Two full lines; a packet that fills it may have been cut by the socket.
constexpr size_t kDomeUdpPacketMax = 128;
constexpr int kDomeUdpPacketsPerPass = 4;
// A socket that could not be opened, or failed a receive, is tried again
// this often.
constexpr uint32_t kDomeUdpRetryMs = 1000;
// A line no row takes is logged by its head alone, up to its first ',' and at
// most this long: a later line may carry a secret in its fields.
constexpr size_t kDomeUnknownHeadLogMax = 8;
// The dome's own lines waiting for the body (domeLinkSend()): one goes a pass.
constexpr size_t kDomeSendQueueDepth = 4;

HardwareSerial& s_slipRing = Serial2;

// What the link task publishes, and what a web server task reads to decide
// "from the linked body" for POST /api/cmd. Short copies under one spinlock.
struct DomeLinkShared {
    bool serialHbEver;
    uint32_t lastSerialHbMs;
    uint32_t paidIp;
    char paidHost[kDomeLinkHostMax + 1];
    DomeLinkTransport shown;
    uint32_t peerIp;
    DomeLinkPeerSource peerSource;
    uint32_t hbRxSerial;
    uint32_t hbRxUdp;
    uint32_t changes;
};

portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
DomeLinkShared s_shared = {};
// Counted from the link task and the web server tasks.
std::atomic<uint32_t> s_rxOverflow{0};
std::atomic<uint32_t> s_rxUnrecognised{0};
std::atomic<uint32_t> s_cmdBadLine{0};
std::atomic<uint32_t> s_txDropped{0};
std::atomic<uint32_t> s_shareReceived{0};
std::atomic<uint32_t> s_shareDropped{0};

// domeLinkSend()'s queue: any task puts, the link task takes. Under s_mux.
char s_sendQueue[kDomeSendQueueDepth][kDomeLinkLineMax + 1];
uint8_t s_sendHead = 0;
uint8_t s_sendCount = 0;

// Owned by the link task.
DomeBodyLinkState s_step = {};
DomeLineReader s_serialReader = {};
DomeLineReader s_usbReader = {};
int s_udp = -1;
uint32_t s_udpOpenFor = 0;  // the dome's address the socket was opened on
uint32_t s_udpRetryAtMs = 0;
bool s_udpOpenWarned = false;
uint8_t s_packet[kDomeUdpPacketMax];
uint32_t s_lookupAnswersSeen = 0;
// The heartbeats this pass's lines brought, for the step.
bool s_passSerialHb = false;
bool s_passUdpHb = false;
uint32_t s_passUdpSender = 0;
// The WiFi share from the body (wifi_share.h), and the shares handed to the
// network task against those answered, so each answer is its own share's.
DomeWifiShareAssembly s_share = {};
uint32_t s_sharesHanded = 0;
uint32_t s_sharesAnswered = 0;
// A line of this pass's UDP packet was a #PAWF: the packet is wiped.
bool s_packetHeldShare = false;

uint32_t paidIpNow() {
    taskENTER_CRITICAL(&s_mux);
    const uint32_t ip = s_shared.paidIp;
    taskEXIT_CRITICAL(&s_mux);
    return ip;
}

void noteUnrecognised(DomeLineSource source, const char* line) {
    s_rxUnrecognised.fetch_add(1, std::memory_order_relaxed);
    size_t head = strcspn(line, ",");
    if (head > kDomeUnknownHeadLogMax) {
        head = kDomeUnknownHeadLogMax;
    }
    // Debug, as the body logs its own unknown lines: until the command table
    // exists every panel line from the body lands here, and the counter says
    // how many.
    PA_LOG_DEBUG(TAG, "unrecognised line (%u): %.*s", (unsigned)source, (int)head, line);
}

void answerShare(bool ok) {
    char line[kDomeLinkLineMax + 1];
    if (domeLinkWriteApWf(line, sizeof(line), ok) > 0) {
        domeLinkSend(line);
    }
    if (ok) {
        s_shareReceived.fetch_add(1, std::memory_order_relaxed);
        PA_LOG_INFO(TAG, "WiFi settings received from the body");
    } else {
        s_shareDropped.fetch_add(1, std::memory_order_relaxed);
        PA_LOG_WARN(TAG, "WiFi settings from the body dropped");
    }
}

// A whole share to the network task, and every copy here wiped. Out of line:
// the save's change is on this frame only while it is handed over.
__attribute__((noinline)) void handShareOver() {
    DomeNetChange change;
    domeWifiShareChangeOf(s_share, &change);
    domeWifiShareAssemblyWipe(s_share);
    const bool taken = domeNetShareSave(change);
    domeWipe(&change, sizeof(change));
    if (taken) {
        s_sharesHanded++;
    } else {
        answerShare(false);
    }
}

// The link pass: a share that stopped coming is dropped, and each share handed
// over is answered once the network task has written it. The network task
// counts only the shares it took from the link, so its done count runs level
// with s_sharesHanded, and an answer is sent for each share done that is not
// answered yet, oldest first.
//
// Each answer reads the one `stored` the network task publishes, its last
// share's. When two shares finish in one pass of this task, both answers carry
// the later share's outcome; the body, which waits only for the share it sent
// last, takes the first of them as that share's and ignores the second
// (include/dome_wifi_share.h domeWifiShareAnswer()), so it still sees the
// right outcome.
void sharePass(uint32_t nowMs) {
    if (domeWifiShareExpire(s_share, nowMs)) {
        answerShare(false);
    }
    DomeNetShareResult result;
    domeNetShareResultRead(&result);
    while (s_sharesAnswered != s_sharesHanded && s_sharesAnswered != result.done) {
        s_sharesAnswered++;
        answerShare(result.stored);
    }
}

// What the link's rows found, applied on the link task.
void applyEffects(const DomeLineEffects& fx) {
    if (fx.serialHb) {
        s_passSerialHb = true;
    }
    if (fx.udpHb) {
        s_passUdpHb = true;
        s_passUdpSender = fx.udpSenderIp;
    }
    if (fx.shareComplete) {
        handShareOver();
    } else if (fx.shareDropped) {
        answerShare(false);
    }
    taskENTER_CRITICAL(&s_mux);
    if (fx.serialHb) {
        s_shared.hbRxSerial++;
    }
    if (fx.udpHb) {
        s_shared.hbRxUdp++;
    }
    if (fx.bodyAddress && (fx.bodyIp != s_shared.paidIp || strcmp(fx.bodyHost, s_shared.paidHost) != 0)) {
        s_shared.paidIp = fx.bodyIp;
        memcpy(s_shared.paidHost, fx.bodyHost, sizeof(s_shared.paidHost));
        s_shared.changes++;
    }
    taskEXIT_CRITICAL(&s_mux);
}

// One line from the slip ring, UDP or USB, on the link task. True when it was
// a #PAWF line, whose every copy the caller wipes: a share line carries the
// body's WiFi password, whatever became of it.
bool submitOnLink(DomeLineSource source, uint32_t senderIp, const char* line, uint32_t nowMs,
                  uint32_t manualBodyIp) {
    // A #PAHB earlier in this pass already counts: the body sends its #PAID
    // straight after the heartbeat it answers.
    const bool serialFresh = s_passSerialHb || domeBodyLinkSerialFresh(s_step, nowMs);
    DomeLineEffects fx = {};
    const DomeLineContext ctx = {source,
                                 domeLineFromBody(source, senderIp, serialFresh, paidIpNow(), manualBodyIp),
                                 senderIp,
                                 &fx,
                                 nowMs,
                                 &s_share};
    const DomeLineAnswer answer = domeLineDispatch(kDomeLineRows, kDomeLineRowCount, ctx, line);
    if (answer.result == DomeResult::kUnknown) {
        noteUnrecognised(source, line);
    }
    applyEffects(fx);
    return fx.wipeLine;
}

void readSlipRing(uint32_t nowMs, uint32_t manualBodyIp) {
    for (int i = 0; i < kDomeStreamBytesPerPass && s_slipRing.available() > 0; i++) {
        switch (domeLineReaderPut(s_serialReader, (char)s_slipRing.read())) {
            case DomeLineFeed::kLine:
                if (submitOnLink(DomeLineSource::kSerial, 0, s_serialReader.line, nowMs, manualBodyIp)) {
                    domeLineReaderWipe(s_serialReader);
                }
                break;
            // A line dropped whole may be share lines run together by a lost
            // line end: what the reader kept of it goes too.
            case DomeLineFeed::kOverflow:
                s_rxOverflow.fetch_add(1, std::memory_order_relaxed);
                domeLineReaderWipe(s_serialReader);
                break;
            case DomeLineFeed::kRefused:
                s_rxUnrecognised.fetch_add(1, std::memory_order_relaxed);
                domeLineReaderWipe(s_serialReader);
                break;
            case DomeLineFeed::kNone:
                break;
        }
    }
}

void readUsb(uint32_t nowMs, uint32_t manualBodyIp) {
    for (int i = 0; i < kDomeStreamBytesPerPass && Serial.available() > 0; i++) {
        switch (domeLineReaderPut(s_usbReader, (char)Serial.read())) {
            case DomeLineFeed::kLine:
                if (domeUsbLineTaken(s_usbReader.line)) {
                    if (submitOnLink(DomeLineSource::kUsb, 0, s_usbReader.line, nowMs, manualBodyIp)) {
                        domeLineReaderWipe(s_usbReader);
                    }
                } else {
                    noteUnrecognised(DomeLineSource::kUsb, s_usbReader.line);
                }
                break;
            // A line dropped whole may be share lines run together by a lost
            // line end: what the reader kept of it goes too.
            case DomeLineFeed::kOverflow:
                s_rxOverflow.fetch_add(1, std::memory_order_relaxed);
                domeLineReaderWipe(s_usbReader);
                break;
            case DomeLineFeed::kRefused:
                s_rxUnrecognised.fetch_add(1, std::memory_order_relaxed);
                domeLineReaderWipe(s_usbReader);
                break;
            case DomeLineFeed::kNone:
                break;
        }
    }
}

// The socket follows the network: opened once the dome has an address, and
// opened again on a new one - another network, the station's address back
// after a loss, or a change between station and access point - so no socket
// outlives the interface it was bound beside. Bound to any address.
void udpFollow(uint32_t ownIp, uint32_t nowMs) {
    if (ownIp == s_udpOpenFor && (s_udp >= 0 || ownIp == 0 || (int32_t)(nowMs - s_udpRetryAtMs) < 0)) {
        return;
    }
    if (s_udp >= 0) {
        close(s_udp);
        s_udp = -1;
    }
    s_udpOpenFor = ownIp;
    if (ownIp == 0) {
        return;
    }
    const int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in local = {};
    local.sin_family = AF_INET;
    local.sin_port = htons(kDomeLinkUdpPort);
    local.sin_addr.s_addr = htonl(INADDR_ANY);
    if (fd < 0 || fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK) != 0 ||
        bind(fd, reinterpret_cast<const sockaddr*>(&local), sizeof(local)) != 0) {
        const int err = errno;
        if (fd >= 0) {
            close(fd);
        }
        s_udpRetryAtMs = nowMs + kDomeUdpRetryMs;
        if (!s_udpOpenWarned) {
            PA_LOG_WARN(TAG, "UDP %u could not be opened (errno %d); trying again every second",
                        (unsigned)kDomeLinkUdpPort, err);
            s_udpOpenWarned = true;
        }
        return;
    }
    s_udp = fd;
    if (s_udpOpenWarned) {
        PA_LOG_WARN(TAG, "UDP %u open after failing", (unsigned)kDomeLinkUdpPort);
        s_udpOpenWarned = false;
    }
}

struct UdpPacketContext {
    uint32_t senderIp;
    uint32_t nowMs;
    uint32_t manualBodyIp;
};

void udpLine(const char* line, void* ctx) {
    const UdpPacketContext* c = static_cast<const UdpPacketContext*>(ctx);
    if (submitOnLink(DomeLineSource::kUdp, c->senderIp, line, c->nowMs, c->manualBodyIp)) {
        s_packetHeldShare = true;
    }
}

void readUdp(uint32_t nowMs, uint32_t manualBodyIp) {
    for (int i = 0; s_udp >= 0 && i < kDomeUdpPacketsPerPass; i++) {
        sockaddr_in from = {};
        socklen_t fromLen = sizeof(from);
        const int n = recvfrom(s_udp, s_packet, sizeof(s_packet), 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (n < 0) {
            if (errno != EWOULDBLOCK && errno != EAGAIN) {
                // Opened again after the same wait as an open that failed.
                PA_LOG_DEBUG(TAG, "UDP receive failed (errno %d)", errno);
                close(s_udp);
                s_udp = -1;
                s_udpRetryAtMs = nowMs + kDomeUdpRetryMs;
            }
            return;
        }
        UdpPacketContext ctx = {ntohl(from.sin_addr.s_addr), nowMs, manualBodyIp};
        s_packetHeldShare = false;
        const uint32_t dropped =
            domeLinePacketSplit(s_packet, (size_t)n, (size_t)n == sizeof(s_packet), udpLine, &ctx);
        if (dropped > 0) {
            s_rxOverflow.fetch_add(dropped, std::memory_order_relaxed);
        }
        if (s_packetHeldShare) {
            domeWipe(s_packet, sizeof(s_packet));
        }
    }
}

void sendSerial(const char* line, size_t len) {
    s_slipRing.write(reinterpret_cast<const uint8_t*>(line), len);
    s_slipRing.write('\r');
}

bool sendUdp(uint32_t peerIp, const char* line, size_t len) {
    if (s_udp < 0) {
        return false;
    }
    char packet[kDomeLinkLineMax + 2];
    memcpy(packet, line, len);
    packet[len] = '\r';
    sockaddr_in to = {};
    to.sin_family = AF_INET;
    to.sin_port = htons(kDomeLinkUdpPort);
    to.sin_addr.s_addr = htonl(peerIp);
    if (sendto(s_udp, packet, len + 1, 0, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) < 0) {
        // A network fault: the next beat tries again, and the shown transport
        // says what the body hears. A dome line sent here is not sent again,
        // and its caller counts it.
        PA_LOG_DEBUG(TAG, "UDP line not sent (errno %d)", errno);
        return false;
    }
    return true;
}

// The first line domeLinkSend() holds, where the step sends it.
void sendQueuedLine(const DomeBodyLinkActions& a) {
    char line[kDomeLinkLineMax + 1];
    taskENTER_CRITICAL(&s_mux);
    const bool have = s_sendCount > 0;
    if (have) {
        memcpy(line, s_sendQueue[s_sendHead], sizeof(line));
        s_sendHead = (uint8_t)((s_sendHead + 1) % kDomeSendQueueDepth);
        s_sendCount--;
    }
    taskEXIT_CRITICAL(&s_mux);
    if (!have) {
        return;
    }
    const size_t len = strnlen(line, kDomeLinkLineMax);
    switch (a.sendQueued) {
        case DomeLinkSendRoute::kSerial:
            sendSerial(line, len);
            break;
        case DomeLinkSendRoute::kUdp:
            if (!sendUdp(a.udpPeerIp, line, len)) {
                s_txDropped.fetch_add(1, std::memory_order_relaxed);
            }
            break;
        case DomeLinkSendRoute::kDrop:
            s_txDropped.fetch_add(1, std::memory_order_relaxed);
            break;
        case DomeLinkSendRoute::kNone:
            break;
    }
}

void publish(const DomeBodyLinkActions& a) {
    taskENTER_CRITICAL(&s_mux);
    if (a.shown != s_shared.shown || a.udpPeerIp != s_shared.peerIp || a.peerSource != s_shared.peerSource) {
        s_shared.shown = a.shown;
        s_shared.peerIp = a.udpPeerIp;
        s_shared.peerSource = a.peerSource;
        s_shared.changes++;
    }
    s_shared.serialHbEver = s_step.serialHbEver;
    s_shared.lastSerialHbMs = s_step.lastSerialHbMs;
    taskEXIT_CRITICAL(&s_mux);
}

void logTransportChange(DomeLinkTransport before, DomeLinkTransport now) {
    if (before == now) {
        return;
    }
    if (now == DOME_LINK_TRANSPORT_DISCONNECTED) {
        PA_LOG_WARN(TAG, "the body link is disconnected");
    } else {
        PA_LOG_INFO(TAG, "the body link is on %s", domeLinkTransportWord(now));
    }
}

void linkPass(uint32_t nowMs) {
    DomeNetView net;
    domeNetViewRead(&net);

    s_passSerialHb = false;
    s_passUdpHb = false;
    s_passUdpSender = 0;
    udpFollow(net.ip, nowMs);
    readSlipRing(nowMs, net.bodyIp);
    readUdp(nowMs, net.bodyIp);
    readUsb(nowMs, net.bodyIp);

    DomeNetLookups lookups;
    domeNetMdnsLookupsRead(&lookups);
    const bool answered = lookups.answers != s_lookupAnswersSeen;
    s_lookupAnswersSeen = lookups.answers;

    DomeBodyLinkInputs in = {};
    // Taken again after the reads: the step counts the serial FIFO from this
    // moment, and the write follows it with only the line's formatting between.
    in.nowMs = millis();
    in.serialHbSeen = s_passSerialHb;
    in.udpHbSeen = s_passUdpHb;
    in.udpSenderIp = s_passUdpSender;
    in.wifiUp = net.ip != 0;
    // mDNS runs only on a joined network (dome_net.h).
    in.lookupAllowed = net.posture == DomeWifiPosture::kStation && net.ip != 0;
    in.manualBodyIp = net.bodyIp;
    in.paidBodyIp = paidIpNow();
    in.mdnsAnswerIp = answered ? lookups.answerIp : 0;
    taskENTER_CRITICAL(&s_mux);
    in.queuedLine = s_sendCount > 0;
    taskEXIT_CRITICAL(&s_mux);
    const DomeLinkTransport before = s_shared.shown;
    const DomeBodyLinkActions a = domeBodyLinkStep(s_step, in);

    if (a.sendSerialHb || a.sendUdpHb) {
        char line[kDomeLinkLineMax + 1];
        const size_t len = domeBodyLinkHeartbeat(line, sizeof(line), PA_FIRMWARE_VERSION, net.posture,
                                                 net.lastError, net.ip);
        if (len > 0 && a.sendSerialHb) {
            sendSerial(line, len);
        }
        if (len > 0 && a.sendUdpHb) {
            sendUdp(a.udpPeerIp, line, len);
        }
    }
    if (a.sendQueued != DomeLinkSendRoute::kNone) {
        sendQueuedLine(a);
    }
    if (a.lookupDue) {
        domeNetMdnsLookupRequest(a.lookupName);
    }
    sharePass(in.nowMs);
    publish(a);
    logTransportChange(before, a.shown);
}

void linkTask(void*) {
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(kDomeLinkTickMs));
        linkPass(millis());
    }
}

}  // namespace

void domeLinkBegin() {
    s_slipRing.begin(kBoardLaneWire_protor2link.baud, SERIAL_8N1, DOME_LINK_RX_PIN, DOME_LINK_TX_PIN);
    // USB may hold half a line, or the noise of the port coming up, from
    // before this start.
    domeLineReaderStartMidLine(s_usbReader);
    domeLineReaderDropLeadingNoise(s_serialReader);
    if (xTaskCreatePinnedToCore(linkTask, "DomeLink", kDomeLinkTaskStackBytes, nullptr, kDomeLinkTaskPriority,
                                nullptr, 0) != pdPASS) {
        // No link: the dome runs its parts on its own (ADR 0072 point 15).
        PA_LOG_ERROR(TAG, "the link task did not start; the dome does not answer the body");
    }
}

void domeLinkStatusRead(DomeLinkStatus* out) {
    DomeNetLookups lookups;
    domeNetMdnsLookupsRead(&lookups);
    DomeLinkStatus st = {};
    taskENTER_CRITICAL(&s_mux);
    st.transport = s_shared.shown;
    st.bodyIp = s_shared.peerIp;
    memcpy(st.bodyHost, s_shared.paidHost, sizeof(st.bodyHost));
    st.peerSource = s_shared.peerSource;
    st.hbRxSerial = s_shared.hbRxSerial;
    st.hbRxUdp = s_shared.hbRxUdp;
    st.changes = s_shared.changes;
    taskEXIT_CRITICAL(&s_mux);
    st.rxOverflow = s_rxOverflow.load(std::memory_order_relaxed);
    st.rxUnrecognised = s_rxUnrecognised.load(std::memory_order_relaxed);
    st.cmdBadLine = s_cmdBadLine.load(std::memory_order_relaxed);
    st.txDropped = s_txDropped.load(std::memory_order_relaxed);
    st.shareReceived = s_shareReceived.load(std::memory_order_relaxed);
    st.shareDropped = s_shareDropped.load(std::memory_order_relaxed);
    st.mdnsLookupFails = lookups.fails;
    *out = st;
}

void domeLinkPaidAddressRead(uint32_t* ip, char (&host)[kDomeLinkHostMax + 1]) {
    taskENTER_CRITICAL(&s_mux);
    *ip = s_shared.paidIp;
    memcpy(host, s_shared.paidHost, sizeof(host));
    taskEXIT_CRITICAL(&s_mux);
}

DomeLineAnswer domeLinkSubmitFromWeb(const char* line, uint32_t senderIp) {
    DomeNetView net;
    domeNetViewRead(&net);
    DomeBodyLinkState serial = {};
    taskENTER_CRITICAL(&s_mux);
    serial.serialHbEver = s_shared.serialHbEver;
    serial.lastSerialHbMs = s_shared.lastSerialHbMs;
    const uint32_t paidIp = s_shared.paidIp;
    taskEXIT_CRITICAL(&s_mux);
    const bool fromBody = domeLineFromBody(DomeLineSource::kApiCmd, senderIp,
                                           domeBodyLinkSerialFresh(serial, millis()), paidIp, net.bodyIp);
    // The link's rows change nothing for a line from here (line_table.h): a
    // #PAWF is blocked and only marks wipeLine, and the route wipes its copy
    // of every line (cmd_route.cpp). So these effects are not applied.
    DomeLineEffects fx = {};
    const DomeLineContext ctx = {DomeLineSource::kApiCmd, fromBody, senderIp, &fx};
    const DomeLineAnswer answer = domeLineDispatch(kDomeLineRows, kDomeLineRowCount, ctx, line);
    if (answer.result == DomeResult::kUnknown) {
        noteUnrecognised(DomeLineSource::kApiCmd, line);
    }
    return answer;
}

void domeLinkCountBadCmd() {
    s_cmdBadLine.fetch_add(1, std::memory_order_relaxed);
}

bool domeLinkSend(const char* line) {
    if (line == nullptr || line[0] == '\0' || strlen(line) > kDomeLinkLineMax) {
        s_txDropped.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    taskENTER_CRITICAL(&s_mux);
    const bool room = s_sendCount < kDomeSendQueueDepth;
    if (room) {
        const uint8_t slot = (uint8_t)((s_sendHead + s_sendCount) % kDomeSendQueueDepth);
        strncpy(s_sendQueue[slot], line, kDomeLinkLineMax);
        s_sendQueue[slot][kDomeLinkLineMax] = '\0';
        s_sendCount++;
    }
    taskEXIT_CRITICAL(&s_mux);
    if (!room) {
        s_txDropped.fetch_add(1, std::memory_order_relaxed);
    }
    return room;
}
