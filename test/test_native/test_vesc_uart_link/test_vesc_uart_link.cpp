// =============================================================================
// test/test_native/test_vesc_uart_link/test_vesc_uart_link.cpp
//
// The Flipsky Mini V6 MK5 VESC UART link (#544, include/vesc_uart_link.h),
// driven through a fake serial: duty to ESC 1 and forwarded to ESC 2, one
// request in flight, ESC 2's id found (one, none, two) or set, and the
// refusal. What the link writes is split back into frames by the codec's own
// receiver, so a frame counts only if a VESC would accept it.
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

    TEST_ASSERT_EQUAL_UINT(2, w.frames);
    assertDuty(w.payload[0], w.len[0], 60000);
    assertForwardedDuty(w.payload[1], w.len[1], 7, -25000);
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
    TEST_ASSERT_TRUE(g_link.requestInFlight);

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
    TEST_ASSERT_FALSE(g_link.requestInFlight);
    TEST_ASSERT_EQUAL_UINT(2, w.frames);
    assertDuty(w.payload[0], w.len[0], 30000);
    assertForwardedDuty(w.payload[1], w.len[1], 42, 40000);
}

// No id: ESC 2 is not on the bus. The link refuses to drive -- ESC 1 is held
// at zero every tick, nothing is forwarded -- and asks nothing more.
void test_no_id_refuses_to_drive() {
    vescUartLinkBegin(&g_link, kVescEsc2CanIdFind);
    vescUartLinkTick(&g_link, kPort, 0, 0, 0);
    takeWritten();

    pingReplies(nullptr, 0);
    vescUartLinkTick(&g_link, kPort, 2600, 600, 600);
    Written w = takeWritten();

    TEST_ASSERT_EQUAL(VescUartLinkState::RefusedNoId, g_link.state);
    TEST_ASSERT_EQUAL_UINT8(0, g_link.pingIdCount);
    TEST_ASSERT_EQUAL_UINT(1, w.frames);
    assertDuty(w.payload[0], w.len[0], 0);

    vescUartLinkTick(&g_link, kPort, 2600 + 2 * kVescPingReplyTimeoutMs, 600, 600);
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
    TEST_ASSERT_EQUAL_UINT(2, w.frames);
    assertDuty(w.payload[0], w.len[0], -100000);
    assertForwardedDuty(w.payload[1], w.len[1], 0, 100000);
}

int main() {
    UNITY_BEGIN();
    RUN_TEST(test_duty_goes_to_esc1_and_forwarded_to_esc2);
    RUN_TEST(test_one_request_in_flight_and_zero_frames_while_it_is_pending);
    RUN_TEST(test_one_id_found_is_esc2);
    RUN_TEST(test_no_id_refuses_to_drive);
    RUN_TEST(test_two_ids_refuse_to_drive);
    RUN_TEST(test_the_override_is_used_without_a_ping);
    return UNITY_END();
}
