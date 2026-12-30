// =============================================================================
// test/test_native/test_vesc_uart_link/test_vesc_uart_link.cpp
//
// The Flipsky Mini V6 MK5 VESC UART link (#544, include/vesc_uart_link.h),
// driven through a fake serial: duty to ESC 1 and forwarded to ESC 2, one
// request in flight, ESC 2's id found (one, none, two) or set, the search
// window that asks again on none, and the refusal; and the reads back (#547): each ESC's app config judged (coasts,
// brakes, unreadable), the telemetry mapped onto DriveFeedback, and duty
// every tick while a read waits. Both feet or neither (#555): the commanded
// duty only while both ESCs answer, zero to both while either is quiet. What the link writes is split back into
// frames by the codec's own receiver, so a frame counts only if a VESC would
// accept it.
// =============================================================================
#include <unity.h>

#include <string.h>

#include "drive_shaper.h"
#include "foot_pulse.h"
#include "vesc_packet.h"
#include "vesc_uart_link.h"

namespace {

// The Maximum duty Setting at its default: the duty goes out as it did
// before the Setting existed.
constexpr uint8_t kFullDuty = kVescMaxDutyPctDefault;

// A UART with nothing on the far end but what a test puts there.
struct FakeSerial {
    uint8_t tx[1024];
    size_t txLen;
    uint8_t rx[600];
    size_t rxLen;
    size_t rxPos;
};

FakeSerial g_serial;

size_t fakeWrite(void* ctx, const uint8_t* data, size_t len) {
    FakeSerial* s = static_cast<FakeSerial*>(ctx);
    TEST_ASSERT_TRUE_MESSAGE(s->txLen + len <= sizeof(s->tx), "fake serial TX overflow");
    memcpy(s->tx + s->txLen, data, len);
    s->txLen += len;
    return len;
}

int fakeRead(void* ctx) {
    FakeSerial* s = static_cast<FakeSerial*>(ctx);
    return s->rxPos < s->rxLen ? s->rx[s->rxPos++] : -1;
}

const VescUartPort kPort = {&g_serial, fakeWrite, fakeRead};

// ESC 1's reply, framed as the ESC frames it.
void escReplies(const uint8_t* payload, size_t len) {
    g_serial.rxLen = vescFramePayload(g_serial.rx, sizeof(g_serial.rx), payload, len);
    g_serial.rxPos = 0;
    TEST_ASSERT_NOT_EQUAL(0, g_serial.rxLen);
}

void pingReplies(const uint8_t* ids, size_t count) {
    uint8_t payload[8] = {kVescCommPingCan};
    if (count != 0) {
        memcpy(payload + 1, ids, count);
    }
    escReplies(payload, 1 + count);
}

// What one tick wrote, split into payloads by the codec's receiver, and the
// bytes themselves as they went on the wire.
struct Written {
    uint8_t bytes[sizeof(FakeSerial::tx)];
    size_t byteLen;
    uint8_t payload[4][16];
    size_t len[4];
    size_t frames;
};

Written takeWritten() {
    Written w = {};
    memcpy(w.bytes, g_serial.tx, g_serial.txLen);
    w.byteLen = g_serial.txLen;
    static VescRxParser rx;
    vescRxReset(&rx);
    for (size_t i = 0; i < g_serial.txLen; ++i) {
        if (vescRxFeedByte(&rx, g_serial.tx[i])) {
            TEST_ASSERT_TRUE(w.frames < 4);
            memcpy(w.payload[w.frames], rx.payload, rx.len);
            w.len[w.frames] = rx.len;
            ++w.frames;
        }
    }
    g_serial.txLen = 0;
    return w;
}

int32_t be32(const uint8_t* p) {
    return (int32_t)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]);
}

// A payload is ESC 1's COMM_SET_DUTY with this duty x 100000.
void assertDuty(const uint8_t* payload, size_t len, int32_t dutyX100000) {
    TEST_ASSERT_EQUAL_UINT(kVescSetDutyPayloadLen, len);
    TEST_ASSERT_EQUAL_UINT8(kVescCommSetDuty, payload[0]);
    TEST_ASSERT_EQUAL_INT32(dutyX100000, be32(payload + 1));
}

// A payload is COMM_SET_DUTY forwarded to canId.
void assertForwardedDuty(const uint8_t* payload, size_t len, uint8_t canId, int32_t dutyX100000) {
    TEST_ASSERT_EQUAL_UINT(2 + kVescSetDutyPayloadLen, len);
    TEST_ASSERT_EQUAL_UINT8(kVescCommForwardCan, payload[0]);
    TEST_ASSERT_EQUAL_UINT8(canId, payload[1]);
    assertDuty(payload + 2, len - 2, dutyX100000);
}

bool isPing(const uint8_t* payload, size_t len) {
    return len == kVescPingCanPayloadLen && payload[0] == kVescCommPingCan;
}

// A payload is a read to ESC 1 (canId < 0) or forwarded to canId.
void assertRead(const uint8_t* payload, size_t len, int canId, uint8_t command) {
    if (canId >= 0) {
        TEST_ASSERT_TRUE(len >= 3);
        TEST_ASSERT_EQUAL_UINT8(kVescCommForwardCan, payload[0]);
        TEST_ASSERT_EQUAL_UINT8((uint8_t)canId, payload[1]);
        payload += 2;
        len -= 2;
    }
    TEST_ASSERT_EQUAL_UINT8(command, payload[0]);
    TEST_ASSERT_EQUAL_UINT(command == kVescCommGetAppconf ? kVescGetAppconfPayloadLen
                                                          : kVescGetValuesSelectivePayloadLen,
                           len);
}

void putBe32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

// An app config reply as confgenerator_serialize_appconf() starts it:
// [17][signature][controller_id][timeout_msec][timeout_brake_current], the
// float in the IEEE layout buffer_append_float32_auto() leaves a normal value
// in, then the rest of a config the link never reads.
void appconfReplies(uint32_t signature, uint8_t controllerId, uint32_t timeoutMsec, float brakeA) {
    uint8_t payload[40] = {kVescCommGetAppconf};
    putBe32(payload + 1, signature);
    payload[5] = controllerId;
    putBe32(payload + 6, timeoutMsec);
    uint32_t bits = 0;
    memcpy(&bits, &brakeA, sizeof(bits));
    putBe32(payload + 10, bits);
    escReplies(payload, sizeof(payload));
}

// A COMM_GET_VALUES_SELECTIVE reply to kVescSelectiveDriveMask.
void valuesReplies(int16_t tempX10, int32_t currentX100, int32_t erpm, int16_t vinX10, uint8_t status) {
    uint8_t payload[18] = {kVescCommGetValuesSelective};
    putBe32(payload + 1, kVescSelectiveDriveMask);
    payload[5] = (uint8_t)((uint16_t)tempX10 >> 8);
    payload[6] = (uint8_t)tempX10;
    putBe32(payload + 7, (uint32_t)currentX100);
    putBe32(payload + 11, (uint32_t)erpm);
    payload[15] = (uint8_t)((uint16_t)vinX10 >> 8);
    payload[16] = (uint8_t)vinX10;
    payload[17] = status;
    escReplies(payload, sizeof(payload));
}

VescUartLink g_link;

// The two ESCs on the far end of the fake serial, each answering or not: one
// 50 Hz tick, and a read it starts is answered by the ESC it was asked of
// when that ESC answers. ESC 2's reads are the ones forwarded over CAN; its
// app config names esc2Id. What the tick wrote is returned.
Written tickWithEscs(uint32_t t, int16_t left, int16_t right, bool esc1Answers, bool esc2Answers,
                     uint8_t esc2Id, uint8_t maxDutyPct = kFullDuty) {
    vescUartLinkTick(&g_link, kPort, t, left, right, maxDutyPct);
    Written w = takeWritten();
    if (w.frames < 3) {
        return w;
    }
    const uint8_t* read = w.payload[w.frames - 1];
    const bool toEsc2 = read[0] == kVescCommForwardCan;
    const uint8_t command = toEsc2 ? read[2] : read[0];
    if (toEsc2 ? !esc2Answers : !esc1Answers) {
        return w;
    }
    if (command == kVescCommGetAppconf) {
        appconfReplies(kVescAppconfSignature602, toEsc2 ? esc2Id : 0, 1000, 5.0f);
    } else if (command == kVescCommGetValuesSelective) {
        valuesReplies(300, 0, 0, 252, 0x00);
    }
    return w;
}

// Ticks from t, both ESCs answering, until both have answered a telemetry
// read; returns the next tick's time.
uint32_t untilBothAnswer(uint32_t t, uint8_t esc2Id) {
    for (int i = 0; i < 50 && g_link.waitingForBoth; ++i, t += 20) {
        tickWithEscs(t, 0, 0, true, true, esc2Id);
    }
    TEST_ASSERT_FALSE_MESSAGE(g_link.waitingForBoth, "both ESCs answered and the feet are still held");
    return t;
}

}  // namespace

void setUp() {
    memset(&g_serial, 0, sizeof(g_serial));
}
void tearDown() {}

// The builder set ESC 2's id: no ping, and every tick carries both feet's
// duty, ESC 1's direct and ESC 2's forwarded to that id. Until both ESCs have
// answered, that duty is zero; once both have, it is the commanded one.
void test_duty_goes_to_esc1_and_forwarded_to_esc2() {
    vescUartLinkBegin(&g_link, 7);
    TEST_ASSERT_EQUAL(VescUartLinkState::Driving, g_link.state);
    TEST_ASSERT_TRUE(g_link.waitingForBoth);

    vescUartLinkTick(&g_link, kPort, 0, 600, -250, kFullDuty);
    Written w = takeWritten();

    // Then, after both duty frames, the first read: ESC 1's app config.
    TEST_ASSERT_EQUAL_UINT(3, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);
    assertForwardedDuty(w.payload[1], w.len[1], 7, 0);
    assertRead(w.payload[2], w.len[2], -1, kVescCommGetAppconf);
    TEST_ASSERT_TRUE(g_link.waitingForBoth);

    const uint32_t t = untilBothAnswer(20, 7);
    vescUartLinkTick(&g_link, kPort, t, 600, -250, kFullDuty);
    w = takeWritten();
    TEST_ASSERT_TRUE(w.frames >= 2);
    assertDuty(w.payload[0], w.len[0], 60000);
    assertForwardedDuty(w.payload[1], w.len[1], 7, -25000);
}

// Discovery starts with one ping, and while it is unanswered no second one
// goes out -- replies are untagged -- however many ticks pass before the
// timeout. Every one of those ticks still writes ESC 1's zero duty frame.
void test_one_request_in_flight_and_zero_frames_while_it_is_pending() {
    vescUartLinkBegin(&g_link, kVescEsc2CanIdFind);

    vescUartLinkTick(&g_link, kPort, 0, 500, 500, kFullDuty);
    Written w = takeWritten();
    TEST_ASSERT_EQUAL_UINT(2, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);
    TEST_ASSERT_TRUE(isPing(w.payload[1], w.len[1]));
    TEST_ASSERT_EQUAL(VescUartRequest::PingCan, g_link.inFlight);

    // 50 Hz for just under the timeout: a zero frame to ESC 1 each tick, and
    // nothing else -- no second ping, nothing forwarded.
    for (uint32_t t = 20; t < kVescPingReplyTimeoutMs; t += 20) {
        vescUartLinkTick(&g_link, kPort, t, 500, 500, kFullDuty);
        w = takeWritten();
        TEST_ASSERT_EQUAL_UINT(1, w.frames);
        assertDuty(w.payload[0], w.len[0], 0);
    }

    // Timed out: the receiver is reset and the one request is asked again.
    vescUartLinkTick(&g_link, kPort, kVescPingReplyTimeoutMs, 500, 500, kFullDuty);
    w = takeWritten();
    TEST_ASSERT_EQUAL_UINT(2, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);
    TEST_ASSERT_TRUE(isPing(w.payload[1], w.len[1]));
    TEST_ASSERT_EQUAL_UINT16(1, g_link.pingTimeouts);
    TEST_ASSERT_EQUAL(VescUartLinkState::Discovering, g_link.state);
}

// ESC 1 lists exactly one id: that is ESC 2, and the next frames go to both,
// held at zero until both ESCs answer a read.
void test_one_id_found_is_esc2() {
    vescUartLinkBegin(&g_link, kVescEsc2CanIdFind);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0, kFullDuty);
    takeWritten();

    const uint8_t ids[] = {42};
    pingReplies(ids, sizeof(ids));
    vescUartLinkTick(&g_link, kPort, 2600, 300, 400, kFullDuty);
    Written w = takeWritten();

    TEST_ASSERT_EQUAL(VescUartLinkState::Driving, g_link.state);
    TEST_ASSERT_EQUAL_UINT8(42, g_link.esc2CanId);
    TEST_ASSERT_TRUE(g_link.esc2CanIdFound);
    TEST_ASSERT_EQUAL(VescUartRequest::Appconf, g_link.inFlight);
    TEST_ASSERT_TRUE(g_link.waitingForBoth);
    TEST_ASSERT_EQUAL_UINT(3, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);
    assertForwardedDuty(w.payload[1], w.len[1], 42, 0);
    assertRead(w.payload[2], w.len[2], -1, kVescCommGetAppconf);
}

// No id inside the search window: ESC 2 may still be starting, so the link
// asks again rather than refusing (kVescEsc2SearchWindowMs, operator
// 2026-12-06 on #545). ESC 1 stays held at zero and nothing is forwarded
// until the id is known; one id in a later reply addresses both, held at
// zero until both ESCs answer.
void test_no_id_inside_the_window_asks_again_then_one_id_drives() {
    vescUartLinkBegin(&g_link, kVescEsc2CanIdFind);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0, kFullDuty);
    takeWritten();

    pingReplies(nullptr, 0);
    vescUartLinkTick(&g_link, kPort, 2600, 600, 600, kFullDuty);
    Written w = takeWritten();

    TEST_ASSERT_EQUAL(VescUartLinkState::Discovering, g_link.state);
    TEST_ASSERT_EQUAL_UINT16(1, g_link.pingEmptyReplies);
    TEST_ASSERT_EQUAL(VescUartRequest::PingCan, g_link.inFlight);
    TEST_ASSERT_EQUAL_UINT(2, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);
    TEST_ASSERT_TRUE(isPing(w.payload[1], w.len[1]));

    const uint8_t id = 42;
    pingReplies(&id, 1);
    vescUartLinkTick(&g_link, kPort, 5200, 300, 400, kFullDuty);
    w = takeWritten();

    TEST_ASSERT_EQUAL(VescUartLinkState::Driving, g_link.state);
    TEST_ASSERT_EQUAL_UINT8(42, g_link.esc2CanId);
    assertDuty(w.payload[0], w.len[0], 0);
    assertForwardedDuty(w.payload[1], w.len[1], 42, 0);
}

// No id once the window has run out, counted from the first ping: ESC 2 is
// not on the bus. The link refuses to drive -- ESC 1 is held at zero every
// tick, nothing is forwarded -- and asks nothing more.
void test_no_id_after_the_window_refuses_to_drive() {
    vescUartLinkBegin(&g_link, kVescEsc2CanIdFind);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0, kFullDuty);
    takeWritten();

    // Asked again once inside the window; the reply to that comes too late.
    pingReplies(nullptr, 0);
    vescUartLinkTick(&g_link, kPort, kVescEsc2SearchWindowMs - 1, 600, 600, kFullDuty);
    takeWritten();
    TEST_ASSERT_EQUAL(VescUartLinkState::Discovering, g_link.state);

    pingReplies(nullptr, 0);
    vescUartLinkTick(&g_link, kPort, kVescEsc2SearchWindowMs, 600, 600, kFullDuty);
    Written w = takeWritten();

    TEST_ASSERT_EQUAL(VescUartLinkState::RefusedNoId, g_link.state);
    TEST_ASSERT_EQUAL_UINT8(0, g_link.pingIdCount);
    TEST_ASSERT_EQUAL_UINT(1, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);

    vescUartLinkTick(&g_link, kPort, kVescEsc2SearchWindowMs + 2 * kVescPingReplyTimeoutMs, 600, 600, kFullDuty);
    w = takeWritten();
    TEST_ASSERT_EQUAL_UINT(1, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);
}

// Two ids: which one is ESC 2 cannot be told (a dual-motor ESC 1 lists its
// own second motor). Refused the same way, with the ids kept for the message.
void test_two_ids_refuse_to_drive() {
    vescUartLinkBegin(&g_link, kVescEsc2CanIdFind);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0, kFullDuty);
    takeWritten();

    const uint8_t ids[] = {3, 9};
    pingReplies(ids, sizeof(ids));
    vescUartLinkTick(&g_link, kPort, 2600, 600, 600, kFullDuty);
    Written w = takeWritten();

    TEST_ASSERT_EQUAL(VescUartLinkState::RefusedManyIds, g_link.state);
    TEST_ASSERT_EQUAL_UINT8(2, g_link.pingIdCount);
    TEST_ASSERT_EQUAL_UINT8(3, g_link.pingIds[0]);
    TEST_ASSERT_EQUAL_UINT8(9, g_link.pingIds[1]);
    TEST_ASSERT_EQUAL_UINT(1, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);
}

// The override wins over the bus: set, the link never pings, so a reply that
// arrives anyway changes nothing.
void test_the_override_is_used_without_a_ping() {
    vescUartLinkBegin(&g_link, 0);
    const uint8_t ids[] = {3, 9};
    pingReplies(ids, sizeof(ids));

    vescUartLinkTick(&g_link, kPort, 0, -1000, 1000, kFullDuty);
    Written w = takeWritten();

    TEST_ASSERT_EQUAL(VescUartLinkState::Driving, g_link.state);
    TEST_ASSERT_FALSE(g_link.esc2CanIdFound);
    TEST_ASSERT_EQUAL_UINT(3, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);
    assertForwardedDuty(w.payload[1], w.len[1], 0, 0);
    assertRead(w.payload[2], w.len[2], -1, kVescCommGetAppconf);
}

// The 1000 ms / 0 A defaults coast, and are judged so; a brake current with a
// timeout brakes. ESC 1 is asked first, then ESC 2 through CAN, each once.
void test_appconf_defaults_warn_and_a_brake_current_is_ok() {
    vescUartLinkBegin(&g_link, 7);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0, kFullDuty);
    takeWritten();

    appconfReplies(kVescAppconfSignature602, 0, 1000, 0.0f);
    vescUartLinkTick(&g_link, kPort, 20, 0, 0, kFullDuty);
    TEST_ASSERT_EQUAL(VescAppconfVerdict::Coasts, g_link.esc[kVescEsc1].appconf);
    TEST_ASSERT_EQUAL_UINT32(1000, g_link.esc[kVescEsc1].timeout.timeoutMsec);
    takeWritten();

    vescUartLinkTick(&g_link, kPort, 40, 0, 0, kFullDuty);
    Written w = takeWritten();
    TEST_ASSERT_EQUAL_UINT(3, w.frames);
    assertRead(w.payload[2], w.len[2], 7, kVescCommGetAppconf);

    appconfReplies(kVescAppconfSignature602, 7, 500, 5.0f);
    vescUartLinkTick(&g_link, kPort, 60, 0, 0, kFullDuty);
    TEST_ASSERT_EQUAL(VescAppconfVerdict::Ok, g_link.esc[kVescEsc2].appconf);
    TEST_ASSERT_EQUAL_FLOAT(5.0f, g_link.esc[kVescEsc2].timeout.timeoutBrakeCurrent);
}

// An ESC on firmware 7.00 (APPCONF_SIGNATURE 2384027283 at release_7_00) is
// judged as one on 6.02: the 0 A default coasts, a brake current brakes.
void test_appconf_on_firmware_7_00_is_judged() {
    vescUartLinkBegin(&g_link, 7);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0, kFullDuty);
    takeWritten();

    appconfReplies(kVescAppconfSignature700, 0, 1000, 0.0f);
    vescUartLinkTick(&g_link, kPort, 20, 0, 0, kFullDuty);
    TEST_ASSERT_EQUAL(VescAppconfVerdict::Coasts, g_link.esc[kVescEsc1].appconf);
    TEST_ASSERT_EQUAL_UINT32(1000, g_link.esc[kVescEsc1].timeout.timeoutMsec);
    takeWritten();

    vescUartLinkTick(&g_link, kPort, 40, 0, 0, kFullDuty);
    takeWritten();
    appconfReplies(kVescAppconfSignature700, 7, 500, 5.0f);
    vescUartLinkTick(&g_link, kPort, 60, 0, 0, kFullDuty);
    TEST_ASSERT_EQUAL(VescAppconfVerdict::Ok, g_link.esc[kVescEsc2].appconf);
    TEST_ASSERT_EQUAL_FLOAT(5.0f, g_link.esc[kVescEsc2].timeout.timeoutBrakeCurrent);
}

// A config whose signature is neither 6.02's nor 7.00's is unreadable, not
// guessed.
void test_appconf_unknown_signature_is_unreadable() {
    vescUartLinkBegin(&g_link, 7);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0, kFullDuty);
    takeWritten();

    appconfReplies(kVescAppconfSignature602 + 1, 0, 1000, 0.0f);
    vescUartLinkTick(&g_link, kPort, 20, 0, 0, kFullDuty);
    TEST_ASSERT_EQUAL(VescAppconfVerdict::Unreadable, g_link.esc[kVescEsc1].appconf);
}

// A read whose reply has not come holds the slot, and every tick still sends
// both duty frames at 50 Hz and nothing else, until the read times out; a
// quiet window follows before the read is asked again. Neither ESC has
// answered yet, so both frames carry zero.
void test_duty_every_tick_while_a_read_is_pending() {
    vescUartLinkBegin(&g_link, 7);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0, kFullDuty);
    takeWritten();

    for (uint32_t t = 20; t < 2 * kVescReadReplyTimeoutMs; t += 20) {
        vescUartLinkTick(&g_link, kPort, t, 400, -400, kFullDuty);
        Written w = takeWritten();
        TEST_ASSERT_EQUAL_UINT(2, w.frames);
        assertDuty(w.payload[0], w.len[0], 0);
        assertForwardedDuty(w.payload[1], w.len[1], 7, 0);
    }
    vescUartLinkTick(&g_link, kPort, 2 * kVescReadReplyTimeoutMs, 400, -400, kFullDuty);
    Written w = takeWritten();
    TEST_ASSERT_EQUAL_UINT(3, w.frames);
    assertRead(w.payload[2], w.len[2], -1, kVescCommGetAppconf);
    TEST_ASSERT_EQUAL_UINT8(2, g_link.esc[kVescEsc1].appconfAttempts);
}

// Both ESCs answering: a telemetry read that waits for its reply does not
// stop the commanded duty, which goes to both every tick until the read
// times out.
void test_commanded_duty_every_tick_while_a_read_is_pending() {
    vescUartLinkBegin(&g_link, 7);
    uint32_t t = untilBothAnswer(0, 7);

    // The next read goes out and is not answered.
    bool asked = false;
    for (int i = 0; i < 10 && !asked; ++i, t += 20) {
        asked = tickWithEscs(t, 400, -400, false, false, 7).frames == 3;
    }
    TEST_ASSERT_TRUE(asked);
    const uint32_t askedAt = t - 20;
    for (; t < askedAt + kVescReadReplyTimeoutMs; t += 20) {
        vescUartLinkTick(&g_link, kPort, t, 400, -400, kFullDuty);
        Written w = takeWritten();
        TEST_ASSERT_EQUAL_UINT(2, w.frames);
        assertDuty(w.payload[0], w.len[0], 40000);
        assertForwardedDuty(w.payload[1], w.len[1], 7, -40000);
    }
}

// ESC 2's id set, and ESC 2 never answers -- a wrong id, or ESC 2 not on the
// CAN bus. ESC 1 answers every read, and still neither foot moves: both get
// zero duty every tick, ESC 2's forwarded to the id set, for as long as it
// stays quiet (#555: one foot driven alone pivots the droid).
void test_an_esc2_that_never_answers_holds_both_feet_at_zero() {
    vescUartLinkBegin(&g_link, 7);
    for (uint32_t t = 0; t <= 3000; t += 20) {
        const Written w = tickWithEscs(t, 800, 800, true, false, 7);
        TEST_ASSERT_TRUE(w.frames >= 2);
        assertDuty(w.payload[0], w.len[0], 0);
        assertForwardedDuty(w.payload[1], w.len[1], 7, 0);
        TEST_ASSERT_TRUE(g_link.waitingForBoth);
    }
    // ESC 1 did answer: it is ESC 2 the feet wait for.
    TEST_ASSERT_TRUE(g_link.esc[kVescEsc1].valuesFresh);
    TEST_ASSERT_FALSE(g_link.esc[kVescEsc2].valuesSeen);
}

// Both answering, the droid drives; ESC 2 drops off mid-drive. Within
// kVescBothAnsweredWindowMs of its last reply both feet are held at zero,
// every tick, while ESC 1 goes on answering; when ESC 2 answers again the
// commanded duty comes back. A hold, not a latch.
void test_esc2_going_quiet_mid_drive_holds_both_feet_until_it_answers() {
    vescUartLinkBegin(&g_link, 7);
    uint32_t t = untilBothAnswer(0, 7);
    const uint32_t esc2LastAnswer = g_link.esc[kVescEsc2].valuesAtMs;

    bool held = false;
    for (; t <= esc2LastAnswer + kVescBothAnsweredWindowMs + 2000; t += 20) {
        const Written w = tickWithEscs(t, 500, 500, true, false, 7);
        TEST_ASSERT_TRUE(w.frames >= 2);
        if (t < esc2LastAnswer + kVescBothAnsweredWindowMs) {
            assertDuty(w.payload[0], w.len[0], 50000);
            assertForwardedDuty(w.payload[1], w.len[1], 7, 50000);
        } else {
            // Past the window, and every tick after it: zero to both.
            held = true;
            assertDuty(w.payload[0], w.len[0], 0);
            assertForwardedDuty(w.payload[1], w.len[1], 7, 0);
            TEST_ASSERT_TRUE(g_link.waitingForBoth);
        }
    }
    TEST_ASSERT_TRUE(held);
    TEST_ASSERT_TRUE(g_link.esc[kVescEsc1].valuesFresh);

    t = untilBothAnswer(t, 7);
    const Written w = tickWithEscs(t, 500, 500, true, true, 7);
    assertDuty(w.payload[0], w.len[0], 50000);
    assertForwardedDuty(w.payload[1], w.len[1], 7, 50000);
}

// One lost telemetry reply, from either ESC, is ridden out: its timeout and
// quiet window keep the reads from going round for 400 ms, and the window is
// sized so the droid does not stop mid-move for that
// (kVescBothAnsweredWindowMs). Each ESC drops exactly one reply here.
void test_one_lost_reply_does_not_stop_the_feet() {
    vescUartLinkBegin(&g_link, 7);
    uint32_t t = untilBothAnswer(0, 7);
    bool droppedEsc1 = false;
    bool droppedEsc2 = false;
    const uint32_t end = t + 4000;
    for (; t < end; t += 20) {
        // Drop the first read to ESC 2 after 1 s, the first to ESC 1 after 2.5 s.
        const bool dropEsc2Now = !droppedEsc2 && t >= end - 3000;
        const bool dropEsc1Now = !droppedEsc1 && t >= end - 1500;
        const Written w = tickWithEscs(t, -300, 300, !dropEsc1Now, !dropEsc2Now, 7);
        if (w.frames == 3) {
            const bool toEsc2 = w.payload[2][0] == kVescCommForwardCan;
            droppedEsc2 = droppedEsc2 || (toEsc2 && dropEsc2Now);
            droppedEsc1 = droppedEsc1 || (!toEsc2 && dropEsc1Now);
        }
        assertDuty(w.payload[0], w.len[0], -30000);
        assertForwardedDuty(w.payload[1], w.len[1], 7, 30000);
    }
    TEST_ASSERT_TRUE(droppedEsc1);
    TEST_ASSERT_TRUE(droppedEsc2);
}

// Maximum duty (#629) at its default, 100 %: what goes on the wire is the
// bytes the link sent before the Setting existed, a foot command / 1000 as
// the duty, to ESC 1 and forwarded to ESC 2, for every foot command.
void test_full_maximum_duty_sends_the_same_bytes_as_before() {
    vescUartLinkBegin(&g_link, 7);
    uint32_t t = untilBothAnswer(0, 7);
    for (int32_t foot = -1000; foot <= 1000; ++foot, t += 20) {
        uint8_t payload[kVescSetDutyPayloadLen];
        TEST_ASSERT_EQUAL_UINT(kVescSetDutyPayloadLen,
                               vescPayloadSetDuty(payload, sizeof(payload), (float)foot / 1000.0f));
        uint8_t esc1[32];
        const size_t esc1Len = vescFramePayload(esc1, sizeof(esc1), payload, sizeof(payload));
        TEST_ASSERT_EQUAL_UINT(kVescSetDutyPayloadLen,
                               vescPayloadSetDuty(payload, sizeof(payload), (float)-foot / 1000.0f));
        uint8_t esc2[32];
        const size_t esc2Len = vescFrameForwardCan(esc2, sizeof(esc2), 7, payload, sizeof(payload));

        const Written w = tickWithEscs(t, (int16_t)foot, (int16_t)-foot, true, true, 7, kFullDuty);
        TEST_ASSERT_TRUE(w.byteLen >= esc1Len + esc2Len);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(esc1, w.bytes, esc1Len);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(esc2, w.bytes + esc1Len, esc2Len);
    }
}

// Below 100 % each foot's duty is scaled by it, forwards and backwards, on
// both ESCs; a percentage above 100 never raises a duty past the foot's own.
void test_maximum_duty_scales_each_foot_and_never_raises_it() {
    vescUartLinkBegin(&g_link, 7);
    uint32_t t = untilBothAnswer(0, 7);

    Written w = tickWithEscs(t, 600, -600, true, true, 7, 40);
    assertDuty(w.payload[0], w.len[0], 24000);
    assertForwardedDuty(w.payload[1], w.len[1], 7, -24000);
    t += 20;
    w = tickWithEscs(t, -1000, 1000, true, true, 7, 40);
    assertDuty(w.payload[0], w.len[0], -40000);
    assertForwardedDuty(w.payload[1], w.len[1], 7, 40000);
    t += 20;
    w = tickWithEscs(t, 600, 250, true, true, 7, 5);
    assertDuty(w.payload[0], w.len[0], 3000);
    assertForwardedDuty(w.payload[1], w.len[1], 7, 1250);

    const uint8_t above[] = {101, 150, 255};
    for (uint8_t pct : above) {
        t += 20;
        w = tickWithEscs(t, 600, -1000, true, true, 7, pct);
        assertDuty(w.payload[0], w.len[0], 60000);
        assertForwardedDuty(w.payload[1], w.len[1], 7, -100000);
    }
}

// A zero foot is a zero duty at every percentage, and the two states that
// send zero whatever the feet ask still do: discovery (ESC 1 only) and
// waiting for both ESCs to answer.
void test_zero_stays_zero_at_every_maximum_duty() {
    vescUartLinkBegin(&g_link, 7);
    uint32_t t = untilBothAnswer(0, 7);
    for (uint16_t pct = 0; pct <= 255; ++pct, t += 20) {
        const Written w = tickWithEscs(t, 0, 0, true, true, 7, (uint8_t)pct);
        assertDuty(w.payload[0], w.len[0], 0);
        assertForwardedDuty(w.payload[1], w.len[1], 7, 0);
    }

    vescUartLinkBegin(&g_link, kVescEsc2CanIdFind);
    vescUartLinkTick(&g_link, kPort, 0, 600, -600, 40);
    Written w = takeWritten();
    TEST_ASSERT_EQUAL_UINT(2, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);
    TEST_ASSERT_TRUE(isPing(w.payload[1], w.len[1]));

    vescUartLinkBegin(&g_link, 7);
    vescUartLinkTick(&g_link, kPort, 0, 600, -600, 40);
    w = takeWritten();
    TEST_ASSERT_TRUE(g_link.waitingForBoth);
    assertDuty(w.payload[0], w.len[0], 0);
    assertForwardedDuty(w.payload[1], w.len[1], 7, 0);
}

// The point of the Setting: with Maximum duty matched to the ESC's own, one
// foot command asks the same duty over VESC UART as the R/C pulse
// footCommandToPulseUs() gives asks of the ESC, within one microsecond of
// pulse. The ESC's side, from spec sheet 8.2 with its deadband at 0 and the
// pulses at 1.0 / 1.5 / 2.0 ms, is (pulse - 1500) / 500 * maximum duty:
// expected, unverified (read from the VESC source, not measured on an ESC).
void test_maximum_duty_matches_what_the_rc_pulse_asks_of_the_esc() {
    const uint8_t matched[] = {5, 40, 95, 100};
    for (uint8_t pct : matched) {
        vescUartLinkBegin(&g_link, 7);
        uint32_t t = untilBothAnswer(0, 7);
        // In the wire's unit, duty x 100000: one microsecond of pulse is
        // 100000 / 500 x pct / 100, 2 x pct.
        const int32_t oneMicrosecond = 2 * pct;
        for (int32_t foot = -1000; foot <= 1000; ++foot, t += 20) {
            const Written w = tickWithEscs(t, (int16_t)foot, (int16_t)foot, true, true, 7, pct);
            const int32_t pulseUs = footCommandToPulseUs((int16_t)foot);
            const int32_t escDuty = (pulseUs - FOOT_PULSE_NEUTRAL_US) * 100000 / FOOT_PULSE_HALF_RANGE_US *
                                    pct / 100;
            TEST_ASSERT_EQUAL_UINT8(kVescCommSetDuty, w.payload[0][0]);
            TEST_ASSERT_EQUAL_UINT8(kVescCommForwardCan, w.payload[1][0]);
            TEST_ASSERT_INT32_WITHIN(oneMicrosecond, escDuty, be32(w.payload[0] + 1));
            TEST_ASSERT_INT32_WITHIN(oneMicrosecond, escDuty, be32(w.payload[1] + 3));
        }
    }
}

// Telemetry: ESC 1 then ESC 2 answer, and the pair becomes one DriveFeedback.
// Electrical RPM over the pole pairs, V x 10 to V x 100, the hotter FET, and
// the Foot Mixer undone: swapped, ESC 2 is the left foot; ESC 1 reversed, its
// readings are negated. The status byte's kill bit is kept per ESC.
void test_telemetry_maps_onto_drive_feedback() {
    vescUartLinkBegin(&g_link, 7);
    g_link.esc[kVescEsc1].appconf = VescAppconfVerdict::Ok;
    g_link.esc[kVescEsc2].appconf = VescAppconfVerdict::Ok;

    vescUartLinkTick(&g_link, kPort, 0, 0, 0, kFullDuty);
    Written w = takeWritten();
    assertRead(w.payload[2], w.len[2], -1, kVescCommGetValuesSelective);
    valuesReplies(412, 250, 3000, 252, 0x00);
    vescUartLinkTick(&g_link, kPort, 20, 0, 0, kFullDuty);
    takeWritten();

    const FootMixSettings mix = {.reverseLeft = true, .reverseRight = false, .swap = true};
    DriveFeedback fb = {};
    TEST_ASSERT_FALSE(vescUartLinkTakeFeedback(&g_link, 15, mix, &fb));

    vescUartLinkTick(&g_link, kPort, 40, 0, 0, kFullDuty);
    w = takeWritten();
    assertRead(w.payload[2], w.len[2], 7, kVescCommGetValuesSelective);
    valuesReplies(455, -120, -4500, 251, 0x02);
    vescUartLinkTick(&g_link, kPort, 60, 0, 0, kFullDuty);

    TEST_ASSERT_TRUE(g_link.esc[kVescEsc2].values.killSwitchActive);
    TEST_ASSERT_FALSE(g_link.esc[kVescEsc1].values.killSwitchActive);
    TEST_ASSERT_TRUE(vescUartLinkTakeFeedback(&g_link, 15, mix, &fb));
    TEST_ASSERT_EQUAL_INT16(2520, fb.batteryRaw);
    TEST_ASSERT_EQUAL_INT16(455, fb.boardTempRaw);
    TEST_ASSERT_EQUAL_INT16(-300, fb.speedL);
    TEST_ASSERT_EQUAL_INT16(-200, fb.speedR);
    TEST_ASSERT_EQUAL_INT16(-120, fb.currentL);
    TEST_ASSERT_EQUAL_INT16(-250, fb.currentR);
    // Swapped, ESC 2's kill bit is the left foot's.
    TEST_ASSERT_TRUE(fb.killReported);
    TEST_ASSERT_TRUE(fb.killL);
    TEST_ASSERT_FALSE(fb.killR);
    TEST_ASSERT_FALSE(vescUartLinkTakeFeedback(&g_link, 15, mix, &fb));
}

// The word GET /api/status carries for the link (#555), one per state, and
// the hold told apart from driving.
void test_the_link_word_names_each_state() {
    vescUartLinkBegin(&g_link, kVescEsc2CanIdFind);
    TEST_ASSERT_EQUAL_STRING("finding", vescUartLinkWord(g_link));
    vescUartLinkBegin(&g_link, 7);
    TEST_ASSERT_EQUAL_STRING("waiting_both", vescUartLinkWord(g_link));
    untilBothAnswer(0, 7);
    TEST_ASSERT_EQUAL_STRING("driving", vescUartLinkWord(g_link));
    g_link.state = VescUartLinkState::RefusedNoId;
    TEST_ASSERT_EQUAL_STRING("refused_no_id", vescUartLinkWord(g_link));
    g_link.state = VescUartLinkState::RefusedManyIds;
    TEST_ASSERT_EQUAL_STRING("refused_many_ids", vescUartLinkWord(g_link));
}

// Whether the last tick held the feet at zero, in every state: outside
// Driving always, and in Driving while waiting for both ESCs. Through a
// mid-drive hold it is true from the tick the hold starts until the tick it
// ends, and false again after.
void test_the_link_says_when_it_held_the_feet() {
    vescUartLinkBegin(&g_link, kVescEsc2CanIdFind);
    TEST_ASSERT_TRUE(vescUartLinkFeetHeld(g_link));
    tickWithEscs(0, 500, 500, true, true, 7);
    TEST_ASSERT_TRUE_MESSAGE(vescUartLinkFeetHeld(g_link), "finding ESC 2 holds the feet");
    g_link.state = VescUartLinkState::RefusedNoId;
    TEST_ASSERT_TRUE(vescUartLinkFeetHeld(g_link));
    g_link.state = VescUartLinkState::RefusedManyIds;
    TEST_ASSERT_TRUE(vescUartLinkFeetHeld(g_link));

    vescUartLinkBegin(&g_link, 7);
    TEST_ASSERT_TRUE_MESSAGE(vescUartLinkFeetHeld(g_link), "no ESC has answered yet");
    uint32_t t = untilBothAnswer(0, 7);
    TEST_ASSERT_FALSE(vescUartLinkFeetHeld(g_link));

    // ESC 2 goes quiet mid-drive: held from the tick the duty goes to zero.
    const uint32_t esc2LastAnswer = g_link.esc[kVescEsc2].valuesAtMs;
    bool held = false;
    for (; t <= esc2LastAnswer + kVescBothAnsweredWindowMs + 500; t += 20) {
        const Written w = tickWithEscs(t, 500, 500, true, false, 7);
        const bool zero = be32(w.payload[0] + 1) == 0;
        TEST_ASSERT_EQUAL(zero, vescUartLinkFeetHeld(g_link));
        held = held || zero;
    }
    TEST_ASSERT_TRUE(held);

    // It answers again: not held from the tick the commanded duty is back.
    for (int i = 0; i < 50 && vescUartLinkFeetHeld(g_link); ++i, t += 20) {
        const Written w = tickWithEscs(t, 500, 500, true, true, 7);
        TEST_ASSERT_EQUAL(be32(w.payload[0] + 1) == 0, vescUartLinkFeetHeld(g_link));
    }
    TEST_ASSERT_FALSE(vescUartLinkFeetHeld(g_link));
}

// The link under the Drive Shaper, in DriveTask's order (src/tasks/drive.cpp):
// whether the last tick held the feet is read first and resets the shaper,
// then the shaped speed goes to the link. A stick held at full through a
// mid-drive hold: zero on the tick the hold ends, then a ramp from zero that
// takes the time to speed, not a jump to the speed the shaper had reached.
void test_a_hold_restarts_the_ramp_from_zero() {
    constexpr int16_t kLimit = 600;
    constexpr int16_t kStick = 600;
    DriveShaperSettings settings = {};
    settings.timeToSpeedMs = 800;
    DriveShaper shaper = {};
    // One DriveTask tick; returns the duty ESC 1 was sent, x 100000.
    auto driveTick = [&](uint32_t t, bool esc2Answers) {
        const bool held = vescUartLinkFeetHeld(g_link);
        const DriveShaped shaped = driveShaperStep(shaper, kStick, 0, held, kLimit, settings);
        const Written w = tickWithEscs(t, shaped.speed, shaped.speed, true, esc2Answers, 7);
        return be32(w.payload[0] + 1);
    };

    vescUartLinkBegin(&g_link, 7);
    uint32_t t = 0;
    for (; t < 3000 && driveTick(t, true) != kStick * 100; t += 20) {
    }
    TEST_ASSERT_TRUE_MESSAGE(t < 3000, "the droid never reached full speed");
    t += 20;

    // ESC 2 goes quiet, the stick still held, until both feet are held.
    for (int i = 0; i < 100 && !g_link.waitingForBoth; ++i, t += 20) {
        driveTick(t, false);
    }
    TEST_ASSERT_TRUE(g_link.waitingForBoth);
    for (int i = 0; i < 50; ++i, t += 20) {
        TEST_ASSERT_EQUAL_INT32(0, driveTick(t, false));
    }

    // It answers again. The tick the hold ends still sends zero.
    bool ended = false;
    for (int i = 0; i < 50 && !ended; ++i, t += 20) {
        const bool wasHeld = g_link.waitingForBoth;
        const int32_t duty = driveTick(t, true);
        ended = wasHeld && !g_link.waitingForBoth;
        TEST_ASSERT_EQUAL_INT32(0, duty);
    }
    TEST_ASSERT_TRUE_MESSAGE(ended, "the hold never ended");

    // Then the ramp, one step a tick from zero, full speed in 800 ms.
    const int32_t step = kLimit * (int32_t)DRIVE_FRAME_PERIOD_MS / settings.timeToSpeedMs;
    TEST_ASSERT_EQUAL_INT32(step * 100, driveTick(t, true));
    int ticks = 1;
    for (t += 20; driveTick(t, true) != kStick * 100; t += 20) {
        ++ticks;
        TEST_ASSERT_TRUE(ticks < 100);
    }
    TEST_ASSERT_EQUAL_INT(settings.timeToSpeedMs / DRIVE_FRAME_PERIOD_MS, ticks + 1);
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_duty_goes_to_esc1_and_forwarded_to_esc2);
    RUN_TEST(test_one_request_in_flight_and_zero_frames_while_it_is_pending);
    RUN_TEST(test_one_id_found_is_esc2);
    RUN_TEST(test_no_id_inside_the_window_asks_again_then_one_id_drives);
    RUN_TEST(test_no_id_after_the_window_refuses_to_drive);
    RUN_TEST(test_two_ids_refuse_to_drive);
    RUN_TEST(test_the_override_is_used_without_a_ping);
    RUN_TEST(test_appconf_defaults_warn_and_a_brake_current_is_ok);
    RUN_TEST(test_appconf_on_firmware_7_00_is_judged);
    RUN_TEST(test_appconf_unknown_signature_is_unreadable);
    RUN_TEST(test_duty_every_tick_while_a_read_is_pending);
    RUN_TEST(test_commanded_duty_every_tick_while_a_read_is_pending);
    RUN_TEST(test_an_esc2_that_never_answers_holds_both_feet_at_zero);
    RUN_TEST(test_esc2_going_quiet_mid_drive_holds_both_feet_until_it_answers);
    RUN_TEST(test_one_lost_reply_does_not_stop_the_feet);
    RUN_TEST(test_full_maximum_duty_sends_the_same_bytes_as_before);
    RUN_TEST(test_maximum_duty_scales_each_foot_and_never_raises_it);
    RUN_TEST(test_zero_stays_zero_at_every_maximum_duty);
    RUN_TEST(test_maximum_duty_matches_what_the_rc_pulse_asks_of_the_esc);
    RUN_TEST(test_telemetry_maps_onto_drive_feedback);
    RUN_TEST(test_the_link_word_names_each_state);
    RUN_TEST(test_the_link_says_when_it_held_the_feet);
    RUN_TEST(test_a_hold_restarts_the_ramp_from_zero);
    return UNITY_END();
}
