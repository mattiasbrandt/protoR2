// =============================================================================
// test/test_native/test_vesc_packet/test_vesc_packet.cpp
//
// Native tests for the VESC packet codec (#540).
//
// Every expected byte sequence below was produced by the VESC firmware's own
// code at vedderb/bldc tag release_6_02 (commit f7c2b34e), compiled on the
// host with -DNO_STM32: comm/packet.c packet_send_packet() over util/crc.c
// crc16(), with reply bodies built by replaying util/buffer.c buffer_append_*
// calls in the order the cited source makes them. Each test names the file,
// line and symbol its bytes come from (line numbers are at that tag).
// =============================================================================
#include <unity.h>
#include <string.h>

#include "vesc_packet.h"

void setUp() {}
void tearDown() {}

namespace {

// Feeds bytes one at a time; returns how many frames completed. The last
// completed payload stays in *p.
int feedAll(VescRxParser* p, const uint8_t* bytes, size_t n) {
    int frames = 0;
    for (size_t i = 0; i < n; ++i) {
        if (vescRxFeedByte(p, bytes[i])) ++frames;
    }
    return frames;
}

// The 300-byte GET_APPCONF reply used for the long-frame path:
// [17][APPCONF_SIGNATURE][controller_id 3][timeout_msec 1000]
// [float32_auto 0.0] then filler byte i = (i * 7) & 0xFF up to 300 bytes.
void buildLongAppconfPayload(uint8_t* p) {
    const uint8_t head[14] = {0x11, 0x1D, 0x00, 0x3A, 0x2C, 0x03,
                              0x00, 0x00, 0x03, 0xE8, 0x00, 0x00, 0x00, 0x00};
    memcpy(p, head, sizeof(head));
    for (size_t i = sizeof(head); i < 300; ++i) p[i] = (uint8_t)(i * 7);
}

}  // namespace

// ---------------------------------------------------------------------------
// CRC-16: util/crc.c:56 crc16(), table at util/crc.c:26.
// ---------------------------------------------------------------------------
void test_crc16_check_value() {
    // crc16((unsigned char*)"123456789", 9) on the vendor code = 0x31C3
    // (the CRC-16/XMODEM check value).
    const uint8_t s[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    TEST_ASSERT_EQUAL_HEX16(0x31C3, vescCrc16(s, sizeof(s)));
}

void test_crc16_matches_vendor_table_entries() {
    // crc16_tab[k] (util/crc.c:26) is the CRC of the single byte k.
    const struct { uint8_t k; uint16_t tab; } rows[] = {
        {0x00, 0x0000}, {0x01, 0x1021}, {0x02, 0x2042}, {0x0F, 0xF1EF},
        {0x10, 0x1231}, {0x1F, 0xE3DE}, {0x20, 0x2462},
    };
    for (const auto& r : rows) {
        TEST_ASSERT_EQUAL_HEX16(r.tab, vescCrc16(&r.k, 1));
    }
}

// ---------------------------------------------------------------------------
// Encoders
// ---------------------------------------------------------------------------

// comm/commands.c:480 case COMM_SET_DUTY divides the int32 by 100000;
// datatypes.h:984 COMM_SET_DUTY = 5; framed by comm/packet.c:41.
void test_set_duty_frames() {
    const struct { float duty; uint8_t frame[10]; } rows[] = {
        {0.6f,   {0x02, 0x05, 0x05, 0x00, 0x00, 0xEA, 0x60, 0xB0, 0x88, 0x03}},
        {-0.25f, {0x02, 0x05, 0x05, 0xFF, 0xFF, 0x9E, 0x58, 0x47, 0x8E, 0x03}},
        {0.0f,   {0x02, 0x05, 0x05, 0x00, 0x00, 0x00, 0x00, 0x23, 0x57, 0x03}},
    };
    for (const auto& r : rows) {
        uint8_t pl[kVescSetDutyPayloadLen];
        TEST_ASSERT_EQUAL(5, (int)vescPayloadSetDuty(pl, sizeof(pl), r.duty));
        uint8_t out[16];
        TEST_ASSERT_EQUAL(10, (int)vescFramePayload(out, sizeof(out), pl, sizeof(pl)));
        TEST_ASSERT_EQUAL_HEX8_ARRAY(r.frame, out, 10);
    }
}

// comm/commands.c:730 case COMM_FORWARD_CAN: data[0] is the CAN id, data + 1
// the inner payload; datatypes.h:1013 COMM_FORWARD_CAN = 34.
void test_forward_can_set_duty_frame() {
    const uint8_t expected[] = {0x02, 0x07, 0x22, 0x07, 0x05, 0x00,
                                0x00, 0xEA, 0x60, 0x76, 0xDC, 0x03};
    uint8_t pl[kVescSetDutyPayloadLen];
    vescPayloadSetDuty(pl, sizeof(pl), 0.6f);
    uint8_t out[16];
    TEST_ASSERT_EQUAL(12, (int)vescFrameForwardCan(out, sizeof(out), 7, pl, sizeof(pl)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, out, sizeof(expected));
}

// comm/commands.c:2259 COMM_PING_CAN; datatypes.h:1041 COMM_PING_CAN = 62.
void test_ping_can_frame() {
    const uint8_t expected[] = {0x02, 0x01, 0x3E, 0xD7, 0x9D, 0x03};
    uint8_t pl[kVescPingCanPayloadLen];
    TEST_ASSERT_EQUAL(1, (int)vescPayloadPingCan(pl, sizeof(pl)));
    uint8_t out[8];
    TEST_ASSERT_EQUAL(6, (int)vescFramePayload(out, sizeof(out), pl, sizeof(pl)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, out, sizeof(expected));
}

// comm/commands.c:380 case COMM_GET_VALUES_SELECTIVE reads a uint32 mask;
// datatypes.h:1029 COMM_GET_VALUES_SELECTIVE = 50.
void test_get_values_selective_frame() {
    const uint8_t expected[] = {0x02, 0x05, 0x32, 0x00, 0x20, 0x01, 0x85, 0x3C, 0xB7, 0x03};
    uint8_t pl[kVescGetValuesSelectivePayloadLen];
    TEST_ASSERT_EQUAL(5, (int)vescPayloadGetValuesSelective(pl, sizeof(pl), kVescSelectiveDriveMask));
    uint8_t out[16];
    TEST_ASSERT_EQUAL(10, (int)vescFramePayload(out, sizeof(out), pl, sizeof(pl)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, out, sizeof(expected));
}

// datatypes.h:996 COMM_GET_APPCONF = 17.
void test_get_appconf_frame() {
    const uint8_t expected[] = {0x02, 0x01, 0x11, 0x02, 0x10, 0x03};
    uint8_t pl[kVescGetAppconfPayloadLen];
    TEST_ASSERT_EQUAL(1, (int)vescPayloadGetAppconf(pl, sizeof(pl)));
    uint8_t out[8];
    TEST_ASSERT_EQUAL(6, (int)vescFramePayload(out, sizeof(out), pl, sizeof(pl)));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, out, sizeof(expected));
}

// comm/packet.c:41 packet_send_packet(): len > 255 uses start byte 3 and a
// 16-bit length.
void test_long_frame_header_and_trailer() {
    static uint8_t pl[300];
    buildLongAppconfPayload(pl);
    static uint8_t out[kVescMaxFrameLen];
    TEST_ASSERT_EQUAL(306, (int)vescFramePayload(out, sizeof(out), pl, sizeof(pl)));
    const uint8_t head[] = {0x03, 0x01, 0x2C};
    const uint8_t tail[] = {0xFE, 0x67, 0x03};
    TEST_ASSERT_EQUAL_HEX8_ARRAY(head, out, 3);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(pl, out + 3, 300);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(tail, out + 303, 3);
}

// comm/packet.c:41 refuses len == 0 and len > PACKET_MAX_PL_LEN
// (comm/packet.h:28); the codec also refuses a buffer that cannot hold the
// whole frame rather than writing part of one.
void test_framer_refuses_empty_oversized_and_short_buffer() {
    static uint8_t pl[kVescMaxPayloadLen + 1];
    static uint8_t out[kVescMaxFrameLen + 8];
    TEST_ASSERT_EQUAL(0, (int)vescFramePayload(out, sizeof(out), pl, 0));
    TEST_ASSERT_EQUAL(0, (int)vescFramePayload(out, sizeof(out), pl, kVescMaxPayloadLen + 1));
    TEST_ASSERT_EQUAL((int)kVescMaxFrameLen,
                      (int)vescFramePayload(out, sizeof(out), pl, kVescMaxPayloadLen));
    const uint8_t one[1] = {0x3E};
    TEST_ASSERT_EQUAL(0, (int)vescFramePayload(out, 5, one, 1));
    TEST_ASSERT_EQUAL(0, (int)vescFrameForwardCan(out, sizeof(out), 7, pl, kVescMaxPayloadLen - 1));
}

// ---------------------------------------------------------------------------
// Decoders
// ---------------------------------------------------------------------------

// comm/commands.c:380 case COMM_GET_VALUES_SELECTIVE, fields appended in
// mask-bit order: bit 0 :392 float16 x1e1, bit 2 :398 float32 x1e2,
// bit 7 :413 float32 x1e0, bit 8 :416 float16 x1e1, bit 21 :469 status byte.
// Values encoded: temp 31.5, current -12.34, rpm -4321, vin 36.9,
// status timeout | kill switch.
void test_selective_reply_decodes_drive_fields_and_status() {
    const uint8_t frame[] = {0x02, 0x12, 0x32, 0x00, 0x20, 0x01, 0x85, 0x01,
                             0x3B, 0xFF, 0xFF, 0xFB, 0x2E, 0xFF, 0xFF, 0xEF,
                             0x1F, 0x01, 0x71, 0x03, 0xB1, 0x78, 0x03};
    VescRxParser rx;
    vescRxReset(&rx);
    TEST_ASSERT_EQUAL(1, feedAll(&rx, frame, sizeof(frame)));
    VescSelectiveValues v;
    TEST_ASSERT_TRUE(vescDecodeSelectiveDriveValues(rx.payload, rx.len, &v));
    TEST_ASSERT_EQUAL_INT16(315, v.tempFetX10);
    TEST_ASSERT_EQUAL_INT32(-1234, v.motorCurrentX100);
    TEST_ASSERT_EQUAL_INT32(-4321, v.erpm);
    TEST_ASSERT_EQUAL_INT16(369, v.inputVoltageX10);
    TEST_ASSERT_TRUE(v.timeoutActive);
    TEST_ASSERT_TRUE(v.killSwitchActive);

    // Status bit 1 alone (commands.c:469: timeout_kill_sw_active() << 1).
    uint8_t pl[18];
    memcpy(pl, rx.payload, sizeof(pl));
    pl[17] = 0x02;
    TEST_ASSERT_TRUE(vescDecodeSelectiveDriveValues(pl, sizeof(pl), &v));
    TEST_ASSERT_FALSE(v.timeoutActive);
    TEST_ASSERT_TRUE(v.killSwitchActive);
}

// A reply to another mask, or of another length, is not decoded as drive data.
void test_selective_reply_rejects_other_mask_or_length() {
    const uint8_t good[18] = {0x32, 0x00, 0x20, 0x01, 0x85, 0x01, 0x3B, 0xFF, 0xFF,
                              0xFB, 0x2E, 0xFF, 0xFF, 0xEF, 0x1F, 0x01, 0x71, 0x03};
    VescSelectiveValues v;
    uint8_t pl[18];
    memcpy(pl, good, sizeof(pl));
    pl[4] = 0x84;  // bit 0 cleared from the echoed mask
    TEST_ASSERT_FALSE(vescDecodeSelectiveDriveValues(pl, sizeof(pl), &v));
    TEST_ASSERT_FALSE(vescDecodeSelectiveDriveValues(good, sizeof(good) - 1, &v));
    memcpy(pl, good, sizeof(pl));
    pl[0] = 0x04;  // COMM_GET_VALUES, not the selective reply
    TEST_ASSERT_FALSE(vescDecodeSelectiveDriveValues(pl, sizeof(pl), &v));
}

// comm/commands.c:2259 COMM_PING_CAN in the blocking thread: one byte per id
// that answered, scanned i = 0..254.
void test_ping_reply_lists_ids() {
    const uint8_t frame[] = {0x02, 0x03, 0x3E, 0x02, 0x07, 0xC8, 0x21, 0x03};
    VescRxParser rx;
    vescRxReset(&rx);
    TEST_ASSERT_EQUAL(1, feedAll(&rx, frame, sizeof(frame)));
    VescPingCanIds ids;
    TEST_ASSERT_TRUE(vescDecodePingCan(rx.payload, rx.len, &ids));
    TEST_ASSERT_EQUAL(2, (int)ids.count);
    TEST_ASSERT_EQUAL_UINT8(2, ids.ids[0]);
    TEST_ASSERT_EQUAL_UINT8(7, ids.ids[1]);

    const uint8_t none[] = {0x02, 0x01, 0x3E, 0xD7, 0x9D, 0x03};
    TEST_ASSERT_EQUAL(1, feedAll(&rx, none, sizeof(none)));
    TEST_ASSERT_TRUE(vescDecodePingCan(rx.payload, rx.len, &ids));
    TEST_ASSERT_EQUAL(0, (int)ids.count);

    const uint8_t unordered[] = {0x3E, 0x07, 0x02};
    TEST_ASSERT_FALSE(vescDecodePingCan(unordered, sizeof(unordered), &ids));
}

// confgenerator.c:206 confgenerator_serialize_appconf(): signature :209,
// controller_id :211, timeout_msec :212, timeout_brake_current :213
// (float32_auto). APPCONF_SIGNATURE confgenerator.h:12. Received through the
// long-frame path, since the real reply is over 255 bytes.
void test_appconf_reply_readable_through_long_frame() {
    static uint8_t pl[300];
    buildLongAppconfPayload(pl);
    static uint8_t frame[kVescMaxFrameLen];
    const size_t n = vescFramePayload(frame, sizeof(frame), pl, sizeof(pl));
    VescRxParser rx;
    vescRxReset(&rx);
    TEST_ASSERT_EQUAL(1, feedAll(&rx, frame, n));
    TEST_ASSERT_EQUAL(300, (int)rx.len);

    VescAppconfTimeout t;
    TEST_ASSERT_EQUAL((int)VescAppconfResult::Readable,
                      (int)vescDecodeAppconfTimeout(rx.payload, rx.len, &t));
    TEST_ASSERT_EQUAL_UINT8(3, t.controllerId);
    TEST_ASSERT_EQUAL_UINT32(1000, t.timeoutMsec);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, t.timeoutBrakeCurrent);
}

// Same layout, short frame: controller_id 9, timeout 250 ms, brake 40 A.
void test_appconf_reply_readable_short_frame() {
    const uint8_t frame[] = {0x02, 0x0E, 0x11, 0x1D, 0x00, 0x3A, 0x2C, 0x09, 0x00, 0x00,
                             0x00, 0xFA, 0x42, 0x20, 0x00, 0x00, 0x7D, 0xA9, 0x03};
    VescRxParser rx;
    vescRxReset(&rx);
    TEST_ASSERT_EQUAL(1, feedAll(&rx, frame, sizeof(frame)));
    VescAppconfTimeout t;
    TEST_ASSERT_EQUAL((int)VescAppconfResult::Readable,
                      (int)vescDecodeAppconfTimeout(rx.payload, rx.len, &t));
    TEST_ASSERT_EQUAL_UINT8(9, t.controllerId);
    TEST_ASSERT_EQUAL_UINT32(250, t.timeoutMsec);
    TEST_ASSERT_EQUAL_FLOAT(40.0f, t.timeoutBrakeCurrent);
}

// Firmware 7.00 (vedderb/bldc tag release_7_00): APPCONF_SIGNATURE is
// 2384027283 (0x8E195E93, confgenerator.h:12), and
// confgenerator_serialize_appconf() (confgenerator.c:219) writes the same
// first fields as 6.02. Payload built by hand from those facts: controller_id
// 4, timeout 1000 ms, brake current 0.0; cut short of its fields it is
// malformed.
void test_appconf_reply_readable_on_firmware_7_00() {
    const uint8_t pl[] = {0x11, 0x8E, 0x19, 0x5E, 0x93, 0x04, 0x00, 0x00,
                          0x03, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x5A, 0x5A};
    VescAppconfTimeout t = {0x55, 0x55555555u, 5.0f};
    TEST_ASSERT_EQUAL((int)VescAppconfResult::Readable,
                      (int)vescDecodeAppconfTimeout(pl, sizeof(pl), &t));
    TEST_ASSERT_EQUAL_UINT8(4, t.controllerId);
    TEST_ASSERT_EQUAL_UINT32(1000, t.timeoutMsec);
    TEST_ASSERT_EQUAL_FLOAT(0.0f, t.timeoutBrakeCurrent);

    TEST_ASSERT_EQUAL((int)VescAppconfResult::Malformed,
                      (int)vescDecodeAppconfTimeout(pl, 9, &t));
}

// #536: any signature but 6.02's or 7.00's APPCONF_SIGNATURE (confgenerator.h:12)
// is unreadable, whatever its length; a known signature too short for its
// fields is malformed.
void test_appconf_unknown_signature_is_unreadable() {
    const uint8_t other[] = {0x11, 0x1D, 0x00, 0x3A, 0x2D};  // signature + 1, nothing else
    VescAppconfTimeout t = {0x55, 0x55555555u, 5.0f};
    TEST_ASSERT_EQUAL((int)VescAppconfResult::Unreadable,
                      (int)vescDecodeAppconfTimeout(other, sizeof(other), &t));
    TEST_ASSERT_EQUAL_UINT8(0x55, t.controllerId);  // untouched

    const uint8_t knownShort[] = {0x11, 0x1D, 0x00, 0x3A, 0x2C, 0x09, 0x00};
    TEST_ASSERT_EQUAL((int)VescAppconfResult::Malformed,
                      (int)vescDecodeAppconfTimeout(knownShort, sizeof(knownShort), &t));
    const uint8_t notAppconf[] = {0x3E, 0x1D, 0x00, 0x3A, 0x2C};
    TEST_ASSERT_EQUAL((int)VescAppconfResult::Malformed,
                      (int)vescDecodeAppconfTimeout(notAppconf, sizeof(notAppconf), &t));
}

// util/buffer.c:123 buffer_append_float32_auto() output for 0.0, 1.0, -2.5,
// 40.0 and 0.1; each must decode to the value that was encoded.
void test_float32_auto_decodes_vendor_encodings() {
    const struct { uint8_t b[4]; float v; } rows[] = {
        {{0x00, 0x00, 0x00, 0x00}, 0.0f},
        {{0x3F, 0x80, 0x00, 0x00}, 1.0f},
        {{0xC0, 0x20, 0x00, 0x00}, -2.5f},
        {{0x42, 0x20, 0x00, 0x00}, 40.0f},
        {{0x3D, 0xCC, 0xCC, 0xCD}, 0.1f},
    };
    for (const auto& r : rows) {
        TEST_ASSERT_EQUAL_FLOAT(r.v, vescDecodeFloat32Auto(r.b));
    }
}

// ---------------------------------------------------------------------------
// Receiver rejection (comm/packet.c:155 try_decode_packet() rules)
// ---------------------------------------------------------------------------

const uint8_t kPingFrame[] = {0x02, 0x01, 0x3E, 0xD7, 0x9D, 0x03};

void test_rx_rejects_bad_crc_then_recovers() {
    uint8_t bad[sizeof(kPingFrame)];
    memcpy(bad, kPingFrame, sizeof(bad));
    bad[4] ^= 0x01;
    VescRxParser rx;
    vescRxReset(&rx);
    TEST_ASSERT_EQUAL(0, feedAll(&rx, bad, sizeof(bad)));
    TEST_ASSERT_EQUAL(1, feedAll(&rx, kPingFrame, sizeof(kPingFrame)));
    TEST_ASSERT_EQUAL(1, (int)rx.len);
    TEST_ASSERT_EQUAL_HEX8(0x3E, rx.payload[0]);
}

void test_rx_rejects_bad_end_byte() {
    uint8_t bad[sizeof(kPingFrame)];
    memcpy(bad, kPingFrame, sizeof(bad));
    bad[5] = 0x04;
    VescRxParser rx;
    vescRxReset(&rx);
    TEST_ASSERT_EQUAL(0, feedAll(&rx, bad, sizeof(bad)));
    TEST_ASSERT_EQUAL(1, feedAll(&rx, kPingFrame, sizeof(kPingFrame)));
}

// A truncated frame never completes; the caller's reply timeout resets the
// parser and the next frame decodes.
void test_rx_truncated_frame_never_completes() {
    VescRxParser rx;
    vescRxReset(&rx);
    TEST_ASSERT_EQUAL(0, feedAll(&rx, kPingFrame, sizeof(kPingFrame) - 1));
    vescRxReset(&rx);
    TEST_ASSERT_EQUAL(1, feedAll(&rx, kPingFrame, sizeof(kPingFrame)));
}

// packet.c:218 rejects len > PACKET_MAX_PL_LEN; :203 rejects a long-form
// length under 255; :196 rejects a zero length; start byte 4 (24-bit form) is
// not accepted when PACKET_MAX_PL_LEN <= 65535.
void test_rx_rejects_oversized_and_misformed_lengths() {
    // 32767. Its length bytes are chosen not to read as a short header when
    // re-scanned: a payload-stage rejection is not re-scanned (vesc_packet.h).
    const uint8_t oversized[] = {0x03, 0x7F, 0xFF};
    const uint8_t longTooShort[] = {0x03, 0x00, 0xFE};  // 254 in long form
    const uint8_t zero[] = {0x02, 0x00};
    const uint8_t start24[] = {0x04, 0x00, 0x00, 0x01, 0x3E, 0xD7, 0x9D, 0x03};
    const uint8_t* cases[] = {oversized, longTooShort, zero, start24};
    const size_t lens[] = {sizeof(oversized), sizeof(longTooShort), sizeof(zero), sizeof(start24)};
    for (size_t c = 0; c < 4; ++c) {
        VescRxParser rx;
        vescRxReset(&rx);
        TEST_ASSERT_EQUAL(0, feedAll(&rx, cases[c], lens[c]));
        // Not left waiting for a payload: the next frame decodes immediately.
        TEST_ASSERT_EQUAL(1, feedAll(&rx, kPingFrame, sizeof(kPingFrame)));
    }
}

// Garbage around and between frames: every frame still decodes, and no input
// writes past the parser's fixed buffer (the struct is the only storage).
void test_rx_garbage_between_frames() {
    const uint8_t noise[] = {0x00, 0xFF, 0x55, 0xAA, 0x11, 0x99, 0x7E};
    VescRxParser rx;
    vescRxReset(&rx);
    TEST_ASSERT_EQUAL(0, feedAll(&rx, noise, sizeof(noise)));
    TEST_ASSERT_EQUAL(1, feedAll(&rx, kPingFrame, sizeof(kPingFrame)));
    TEST_ASSERT_EQUAL(0, feedAll(&rx, noise, sizeof(noise)));
    TEST_ASSERT_EQUAL(1, feedAll(&rx, kPingFrame, sizeof(kPingFrame)));

    // A long run of pseudo-random bytes, then a real frame after a reset.
    uint32_t s = 0x12345678u;
    for (int i = 0; i < 20000; ++i) {
        s = s * 1664525u + 1013904223u;
        vescRxFeedByte(&rx, (uint8_t)(s >> 24));
        TEST_ASSERT_TRUE(rx.idx <= kVescMaxPayloadLen);
    }
    vescRxReset(&rx);
    TEST_ASSERT_EQUAL(1, feedAll(&rx, kPingFrame, sizeof(kPingFrame)));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_crc16_check_value);
    RUN_TEST(test_crc16_matches_vendor_table_entries);
    RUN_TEST(test_set_duty_frames);
    RUN_TEST(test_forward_can_set_duty_frame);
    RUN_TEST(test_ping_can_frame);
    RUN_TEST(test_get_values_selective_frame);
    RUN_TEST(test_get_appconf_frame);
    RUN_TEST(test_long_frame_header_and_trailer);
    RUN_TEST(test_framer_refuses_empty_oversized_and_short_buffer);
    RUN_TEST(test_selective_reply_decodes_drive_fields_and_status);
    RUN_TEST(test_selective_reply_rejects_other_mask_or_length);
    RUN_TEST(test_ping_reply_lists_ids);
    RUN_TEST(test_appconf_reply_readable_through_long_frame);
    RUN_TEST(test_appconf_reply_readable_short_frame);
    RUN_TEST(test_appconf_reply_readable_on_firmware_7_00);
    RUN_TEST(test_appconf_unknown_signature_is_unreadable);
    RUN_TEST(test_float32_auto_decodes_vendor_encodings);
    RUN_TEST(test_rx_rejects_bad_crc_then_recovers);
    RUN_TEST(test_rx_rejects_bad_end_byte);
    RUN_TEST(test_rx_truncated_frame_never_completes);
    RUN_TEST(test_rx_rejects_oversized_and_misformed_lengths);
    RUN_TEST(test_rx_garbage_between_frames);
    return UNITY_END();
}
