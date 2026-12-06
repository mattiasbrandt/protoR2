// =============================================================================
// test/test_native/test_vesc_uart_link/test_vesc_uart_link.cpp
//
// The Flipsky Mini V6 MK5 VESC UART link (#544, include/vesc_uart_link.h),
// driven through a fake serial: duty to ESC 1 and forwarded to ESC 2, one
// request in flight, ESC 2's id found (one, none, two) or set, the search
// window that asks again on none, and the refusal; and the reads back (#547): each ESC's app config judged (coasts,
// brakes, unreadable), the telemetry mapped onto DriveFeedback, and duty
// every tick while a read waits. What the link writes is split back into
// frames by the codec's own receiver, so a frame counts only if a VESC would
// accept it.
// =============================================================================
#include <unity.h>

#include <string.h>

#include "vesc_packet.h"
#include "vesc_uart_link.h"

namespace {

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

// What one tick wrote, split into payloads by the codec's receiver.
struct Written {
    uint8_t payload[4][16];
    size_t len[4];
    size_t frames;
};

Written takeWritten() {
    Written w = {};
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

}  // namespace

void setUp() {
    memset(&g_serial, 0, sizeof(g_serial));
}
void tearDown() {}

// The builder set ESC 2's id: no ping, and every tick carries both feet's
// duty, ESC 1's direct and ESC 2's forwarded to that id.
void test_duty_goes_to_esc1_and_forwarded_to_esc2() {
    vescUartLinkBegin(&g_link, 7);
    TEST_ASSERT_EQUAL(VescUartLinkState::Driving, g_link.state);

    vescUartLinkTick(&g_link, kPort, 0, 600, -250);
    Written w = takeWritten();

    // Then, after both duty frames, the first read: ESC 1's app config.
    TEST_ASSERT_EQUAL_UINT(3, w.frames);
    assertDuty(w.payload[0], w.len[0], 60000);
    assertForwardedDuty(w.payload[1], w.len[1], 7, -25000);
    assertRead(w.payload[2], w.len[2], -1, kVescCommGetAppconf);
}

// Discovery starts with one ping, and while it is unanswered no second one
// goes out -- replies are untagged -- however many ticks pass before the
// timeout. Every one of those ticks still writes ESC 1's zero duty frame.
void test_one_request_in_flight_and_zero_frames_while_it_is_pending() {
    vescUartLinkBegin(&g_link, kVescEsc2CanIdFind);

    vescUartLinkTick(&g_link, kPort, 0, 500, 500);
    Written w = takeWritten();
    TEST_ASSERT_EQUAL_UINT(2, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);
    TEST_ASSERT_TRUE(isPing(w.payload[1], w.len[1]));
    TEST_ASSERT_EQUAL(VescUartRequest::PingCan, g_link.inFlight);

    // 50 Hz for just under the timeout: a zero frame to ESC 1 each tick, and
    // nothing else -- no second ping, nothing forwarded.
    for (uint32_t t = 20; t < kVescPingReplyTimeoutMs; t += 20) {
        vescUartLinkTick(&g_link, kPort, t, 500, 500);
        w = takeWritten();
        TEST_ASSERT_EQUAL_UINT(1, w.frames);
        assertDuty(w.payload[0], w.len[0], 0);
    }

    // Timed out: the receiver is reset and the one request is asked again.
    vescUartLinkTick(&g_link, kPort, kVescPingReplyTimeoutMs, 500, 500);
    w = takeWritten();
    TEST_ASSERT_EQUAL_UINT(2, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);
    TEST_ASSERT_TRUE(isPing(w.payload[1], w.len[1]));
    TEST_ASSERT_EQUAL_UINT16(1, g_link.pingTimeouts);
    TEST_ASSERT_EQUAL(VescUartLinkState::Discovering, g_link.state);
}

// ESC 1 lists exactly one id: that is ESC 2, and the next frames drive both.
void test_one_id_found_is_esc2() {
    vescUartLinkBegin(&g_link, kVescEsc2CanIdFind);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0);
    takeWritten();

    const uint8_t ids[] = {42};
    pingReplies(ids, sizeof(ids));
    vescUartLinkTick(&g_link, kPort, 2600, 300, 400);
    Written w = takeWritten();

    TEST_ASSERT_EQUAL(VescUartLinkState::Driving, g_link.state);
    TEST_ASSERT_EQUAL_UINT8(42, g_link.esc2CanId);
    TEST_ASSERT_TRUE(g_link.esc2CanIdFound);
    TEST_ASSERT_EQUAL(VescUartRequest::Appconf, g_link.inFlight);
    TEST_ASSERT_EQUAL_UINT(3, w.frames);
    assertDuty(w.payload[0], w.len[0], 30000);
    assertForwardedDuty(w.payload[1], w.len[1], 42, 40000);
    assertRead(w.payload[2], w.len[2], -1, kVescCommGetAppconf);
}

// No id inside the search window: ESC 2 may still be starting, so the link
// asks again rather than refusing (kVescEsc2SearchWindowMs, operator
// 2026-12-06 on #545). ESC 1 stays held at zero and nothing is forwarded
// until the id is known; one id in a later reply drives.
void test_no_id_inside_the_window_asks_again_then_one_id_drives() {
    vescUartLinkBegin(&g_link, kVescEsc2CanIdFind);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0);
    takeWritten();

    pingReplies(nullptr, 0);
    vescUartLinkTick(&g_link, kPort, 2600, 600, 600);
    Written w = takeWritten();

    TEST_ASSERT_EQUAL(VescUartLinkState::Discovering, g_link.state);
    TEST_ASSERT_EQUAL_UINT16(1, g_link.pingEmptyReplies);
    TEST_ASSERT_EQUAL(VescUartRequest::PingCan, g_link.inFlight);
    TEST_ASSERT_EQUAL_UINT(2, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);
    TEST_ASSERT_TRUE(isPing(w.payload[1], w.len[1]));

    const uint8_t id = 42;
    pingReplies(&id, 1);
    vescUartLinkTick(&g_link, kPort, 5200, 300, 400);
    w = takeWritten();

    TEST_ASSERT_EQUAL(VescUartLinkState::Driving, g_link.state);
    TEST_ASSERT_EQUAL_UINT8(42, g_link.esc2CanId);
    assertDuty(w.payload[0], w.len[0], 30000);
    assertForwardedDuty(w.payload[1], w.len[1], 42, 40000);
}

// No id once the window has run out, counted from the first ping: ESC 2 is
// not on the bus. The link refuses to drive -- ESC 1 is held at zero every
// tick, nothing is forwarded -- and asks nothing more.
void test_no_id_after_the_window_refuses_to_drive() {
    vescUartLinkBegin(&g_link, kVescEsc2CanIdFind);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0);
    takeWritten();

    // Asked again once inside the window; the reply to that comes too late.
    pingReplies(nullptr, 0);
    vescUartLinkTick(&g_link, kPort, kVescEsc2SearchWindowMs - 1, 600, 600);
    takeWritten();
    TEST_ASSERT_EQUAL(VescUartLinkState::Discovering, g_link.state);

    pingReplies(nullptr, 0);
    vescUartLinkTick(&g_link, kPort, kVescEsc2SearchWindowMs, 600, 600);
    Written w = takeWritten();

    TEST_ASSERT_EQUAL(VescUartLinkState::RefusedNoId, g_link.state);
    TEST_ASSERT_EQUAL_UINT8(0, g_link.pingIdCount);
    TEST_ASSERT_EQUAL_UINT(1, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);

    vescUartLinkTick(&g_link, kPort, kVescEsc2SearchWindowMs + 2 * kVescPingReplyTimeoutMs, 600, 600);
    w = takeWritten();
    TEST_ASSERT_EQUAL_UINT(1, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);
}

// Two ids: which one is ESC 2 cannot be told (a dual-motor ESC 1 lists its
// own second motor). Refused the same way, with the ids kept for the message.
void test_two_ids_refuse_to_drive() {
    vescUartLinkBegin(&g_link, kVescEsc2CanIdFind);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0);
    takeWritten();

    const uint8_t ids[] = {3, 9};
    pingReplies(ids, sizeof(ids));
    vescUartLinkTick(&g_link, kPort, 2600, 600, 600);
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

    vescUartLinkTick(&g_link, kPort, 0, -1000, 1000);
    Written w = takeWritten();

    TEST_ASSERT_EQUAL(VescUartLinkState::Driving, g_link.state);
    TEST_ASSERT_FALSE(g_link.esc2CanIdFound);
    TEST_ASSERT_EQUAL_UINT(3, w.frames);
    assertDuty(w.payload[0], w.len[0], -100000);
    assertForwardedDuty(w.payload[1], w.len[1], 0, 100000);
    assertRead(w.payload[2], w.len[2], -1, kVescCommGetAppconf);
}

// The 1000 ms / 0 A defaults coast, and are judged so; a brake current with a
// timeout brakes. ESC 1 is asked first, then ESC 2 through CAN, each once.
void test_appconf_defaults_warn_and_a_brake_current_is_ok() {
    vescUartLinkBegin(&g_link, 7);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0);
    takeWritten();

    appconfReplies(kVescAppconfSignature, 0, 1000, 0.0f);
    vescUartLinkTick(&g_link, kPort, 20, 0, 0);
    TEST_ASSERT_EQUAL(VescAppconfVerdict::Coasts, g_link.esc[kVescEsc1].appconf);
    TEST_ASSERT_EQUAL_UINT32(1000, g_link.esc[kVescEsc1].timeout.timeoutMsec);
    takeWritten();

    vescUartLinkTick(&g_link, kPort, 40, 0, 0);
    Written w = takeWritten();
    TEST_ASSERT_EQUAL_UINT(3, w.frames);
    assertRead(w.payload[2], w.len[2], 7, kVescCommGetAppconf);

    appconfReplies(kVescAppconfSignature, 7, 500, 5.0f);
    vescUartLinkTick(&g_link, kPort, 60, 0, 0);
    TEST_ASSERT_EQUAL(VescAppconfVerdict::Ok, g_link.esc[kVescEsc2].appconf);
    TEST_ASSERT_EQUAL_FLOAT(5.0f, g_link.esc[kVescEsc2].timeout.timeoutBrakeCurrent);
}

// A config whose signature is not firmware 6.02's is unreadable, not guessed.
void test_appconf_unknown_signature_is_unreadable() {
    vescUartLinkBegin(&g_link, 7);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0);
    takeWritten();

    appconfReplies(kVescAppconfSignature + 1, 0, 1000, 0.0f);
    vescUartLinkTick(&g_link, kPort, 20, 0, 0);
    TEST_ASSERT_EQUAL(VescAppconfVerdict::Unreadable, g_link.esc[kVescEsc1].appconf);
    TEST_ASSERT_EQUAL_UINT32(kVescAppconfSignature + 1, g_link.esc[kVescEsc1].appconfSignature);
}

// A read whose reply has not come holds the slot, and every tick still sends
// both duty frames at 50 Hz and nothing else, until the read times out; a
// quiet window follows before the read is asked again.
void test_duty_every_tick_while_a_read_is_pending() {
    vescUartLinkBegin(&g_link, 7);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0);
    takeWritten();

    for (uint32_t t = 20; t < 2 * kVescReadReplyTimeoutMs; t += 20) {
        vescUartLinkTick(&g_link, kPort, t, 400, -400);
        Written w = takeWritten();
        TEST_ASSERT_EQUAL_UINT(2, w.frames);
        assertDuty(w.payload[0], w.len[0], 40000);
        assertForwardedDuty(w.payload[1], w.len[1], 7, -40000);
    }
    vescUartLinkTick(&g_link, kPort, 2 * kVescReadReplyTimeoutMs, 400, -400);
    Written w = takeWritten();
    TEST_ASSERT_EQUAL_UINT(3, w.frames);
    assertRead(w.payload[2], w.len[2], -1, kVescCommGetAppconf);
    TEST_ASSERT_EQUAL_UINT8(2, g_link.esc[kVescEsc1].appconfAttempts);
}

// Telemetry: ESC 1 then ESC 2 answer, and the pair becomes one DriveFeedback.
// Electrical RPM over the pole pairs, V x 10 to V x 100, the hotter FET, and
// the Foot Mixer undone: swapped, ESC 2 is the left foot; ESC 1 reversed, its
// readings are negated. The status byte's kill bit is kept per ESC.
void test_telemetry_maps_onto_drive_feedback() {
    vescUartLinkBegin(&g_link, 7);
    g_link.esc[kVescEsc1].appconf = VescAppconfVerdict::Ok;
    g_link.esc[kVescEsc2].appconf = VescAppconfVerdict::Ok;

    vescUartLinkTick(&g_link, kPort, 0, 0, 0);
    Written w = takeWritten();
    assertRead(w.payload[2], w.len[2], -1, kVescCommGetValuesSelective);
    valuesReplies(412, 250, 3000, 252, 0x00);
    vescUartLinkTick(&g_link, kPort, 20, 0, 0);
    takeWritten();

    const FootMixSettings mix = {.reverseLeft = true, .reverseRight = false, .swap = true};
    DriveFeedback fb = {};
    TEST_ASSERT_FALSE(vescUartLinkTakeFeedback(&g_link, 15, mix, &fb));

    vescUartLinkTick(&g_link, kPort, 40, 0, 0);
    w = takeWritten();
    assertRead(w.payload[2], w.len[2], 7, kVescCommGetValuesSelective);
    valuesReplies(455, -120, -4500, 251, 0x02);
    vescUartLinkTick(&g_link, kPort, 60, 0, 0);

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
    RUN_TEST(test_appconf_unknown_signature_is_unreadable);
    RUN_TEST(test_duty_every_tick_while_a_read_is_pending);
    RUN_TEST(test_telemetry_maps_onto_drive_feedback);
    return UNITY_END();
}
