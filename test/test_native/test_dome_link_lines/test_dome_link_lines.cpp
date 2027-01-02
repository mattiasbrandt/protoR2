// =============================================================================
// test/test_native/test_dome_link_lines/test_dome_link_lines.cpp
//
// The one definition of the protoR2link lines with fields
// (include/dome_link_lines.h), compiled into both firmwares: each line is
// written and read back field for field, the longest of each fits the
// 63-character line, and a line with a field this reader does not know still
// reads. Also the rule that keeps the body's own link lines out of the queue
// anyone else may fill.
// =============================================================================
#include <unity.h>

#include <stdio.h>
#include <string.h>

#include "dome_link_lines.h"

namespace {

constexpr uint32_t kAddress = (10u << 24) | (0u << 16) | (0u << 8) | 30u;
constexpr uint32_t kWidestAddress = 0xFFFFFFFFu;

DomeLinkApHb heartbeat(const char* fw, const char* version, DomeLinkWifi wifi, uint32_t ip) {
    DomeLinkApHb hb = {};
    strcpy(hb.fw, fw);
    strcpy(hb.version, version);
    hb.wifi = wifi;
    hb.ip = ip;
    return hb;
}

}  // namespace

void setUp(void) {
}

void tearDown(void) {
}

void test_the_dome_heartbeat_is_written_in_its_field_order(void) {
    char line[kDomeLinkLineMax + 1];
    TEST_ASSERT_GREATER_THAN(0, domeLinkWriteApHb(line, sizeof(line), "p2a", "1.12.0", DomeLinkWifi::kOk, kAddress));
    TEST_ASSERT_EQUAL_STRING("#APHB,fw=p2a,v=1.12.0,w=ok,ip=10.0.0.30", line);

    // No address: ip is left out.
    TEST_ASSERT_GREATER_THAN(0, domeLinkWriteApHb(line, sizeof(line), "p2a", "1.12.0", DomeLinkWifi::kAp, 0));
    TEST_ASSERT_EQUAL_STRING("#APHB,fw=p2a,v=1.12.0,w=ap", line);
}

void test_the_dome_heartbeat_reads_back_field_for_field(void) {
    const DomeLinkWifi words[] = {DomeLinkWifi::kOk,   DomeLinkWifi::kAuth, DomeLinkWifi::kNotFound,
                                  DomeLinkWifi::kNoIp, DomeLinkWifi::kErr,  DomeLinkWifi::kAp,
                                  DomeLinkWifi::kRecovery};
    for (DomeLinkWifi wifi : words) {
        char line[kDomeLinkLineMax + 1];
        TEST_ASSERT_GREATER_THAN(0, domeLinkWriteApHb(line, sizeof(line), "p2a", "v1.12.0-3-gabc", wifi, kAddress));
        DomeLinkApHb back = {};
        TEST_ASSERT_TRUE_MESSAGE(domeLinkReadApHb(line, &back), line);
        TEST_ASSERT_EQUAL_STRING("p2a", back.fw);
        TEST_ASSERT_EQUAL_STRING("v1.12.0-3-gabc", back.version);
        TEST_ASSERT_EQUAL_UINT8((uint8_t)wifi, (uint8_t)back.wifi);
        TEST_ASSERT_EQUAL_UINT32(kAddress, back.ip);
    }
}

void test_the_longest_dome_heartbeat_fits_the_line(void) {
    // The version at its longest and past it (it is cut to 20), the longest
    // WiFi word and the longest address.
    char longVersion[64];
    memset(longVersion, '9', sizeof(longVersion) - 1);
    longVersion[sizeof(longVersion) - 1] = '\0';
    DomeLinkApHb hb = {};
    strcpy(hb.fw, "p2a");
    hb.ip = kWidestAddress;
    size_t longest = 0;
    const DomeLinkWifi words[] = {DomeLinkWifi::kOk,   DomeLinkWifi::kAuth, DomeLinkWifi::kNotFound,
                                  DomeLinkWifi::kNoIp, DomeLinkWifi::kErr,  DomeLinkWifi::kAp,
                                  DomeLinkWifi::kRecovery};
    for (DomeLinkWifi wifi : words) {
        hb.wifi = wifi;
        char line[kDomeLinkLineMax + 1];
        const size_t written = domeLinkWriteApHb(line, sizeof(line), hb.fw, longVersion, wifi, hb.ip);
        TEST_ASSERT_GREATER_THAN(0, written);
        TEST_ASSERT_EQUAL_size_t(strlen(line), written);
        if (written > longest) {
            longest = written;
        }
        DomeLinkApHb back = {};
        TEST_ASSERT_TRUE(domeLinkReadApHb(line, &back));
        TEST_ASSERT_EQUAL_size_t(kDomeLinkVersionMax, strlen(back.version));
        TEST_ASSERT_EQUAL_UINT32(kWidestAddress, back.ip);
    }
    TEST_ASSERT_EQUAL_size_t(61, longest);
    TEST_ASSERT_LESS_OR_EQUAL_size_t(kDomeLinkLineMax, longest);
}

void test_a_bare_dome_heartbeat_reads_with_no_fields(void) {
    DomeLinkApHb back = heartbeat("x", "y", DomeLinkWifi::kOk, 1);
    TEST_ASSERT_TRUE(domeLinkReadApHb("#APHB", &back));
    TEST_ASSERT_EQUAL_STRING("", back.fw);
    TEST_ASSERT_EQUAL_STRING("", back.version);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeLinkWifi::kUnknown, (uint8_t)back.wifi);
    TEST_ASSERT_EQUAL_UINT32(0, back.ip);
}

void test_a_dome_heartbeat_with_a_field_it_does_not_know_still_reads(void) {
    DomeLinkApHb back = {};
    TEST_ASSERT_TRUE(domeLinkReadApHb("#APHB,ip=10.0.0.30,zz=later,fw=p2a,w=nf,v=1.12.0", &back));
    TEST_ASSERT_EQUAL_STRING("p2a", back.fw);
    TEST_ASSERT_EQUAL_STRING("1.12.0", back.version);
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeLinkWifi::kNotFound, (uint8_t)back.wifi);
    TEST_ASSERT_EQUAL_UINT32(kAddress, back.ip);

    // A WiFi word a later dome adds reads as unknown, not as a failure.
    TEST_ASSERT_TRUE(domeLinkReadApHb("#APHB,fw=p2a,w=later", &back));
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeLinkWifi::kUnknown, (uint8_t)back.wifi);
}

void test_only_a_dome_heartbeat_reads_as_one(void) {
    DomeLinkApHb back = {};
    TEST_ASSERT_FALSE(domeLinkReadApHb("#APHBX,fw=p2a", &back));
    TEST_ASSERT_FALSE(domeLinkReadApHb("#PAHB", &back));
    TEST_ASSERT_FALSE(domeLinkReadApHb("", &back));
    TEST_ASSERT_FALSE(domeLinkReadApHb(nullptr, &back));
}

void test_the_body_address_line_is_written_and_read_back(void) {
    DomeLinkPaId id = {};
    id.ip = kAddress;
    strcpy(id.host, "artoo");
    char line[kDomeLinkLineMax + 1];
    TEST_ASSERT_GREATER_THAN(0, domeLinkWritePaId(line, sizeof(line), id));
    TEST_ASSERT_EQUAL_STRING("#PAID,ip=10.0.0.30,host=artoo", line);

    DomeLinkPaId back = {};
    TEST_ASSERT_TRUE(domeLinkReadPaId(line, &back));
    TEST_ASSERT_EQUAL_UINT32(kAddress, back.ip);
    TEST_ASSERT_EQUAL_STRING("artoo", back.host);
}

void test_the_longest_body_address_line_fits_the_line(void) {
    DomeLinkPaId id = {};
    id.ip = kWidestAddress;
    memset(id.host, 'h', kDomeLinkHostMax);
    id.host[kDomeLinkHostMax] = '\0';
    char line[kDomeLinkLineMax + 1];
    const size_t written = domeLinkWritePaId(line, sizeof(line), id);
    TEST_ASSERT_GREATER_THAN(0, written);
    TEST_ASSERT_LESS_OR_EQUAL_size_t(kDomeLinkLineMax, written);

    DomeLinkPaId back = {};
    TEST_ASSERT_TRUE(domeLinkReadPaId(line, &back));
    TEST_ASSERT_EQUAL_UINT32(kWidestAddress, back.ip);
    TEST_ASSERT_EQUAL_STRING(id.host, back.host);
}

void test_a_body_address_line_with_a_field_it_does_not_know_still_reads(void) {
    DomeLinkPaId back = {};
    TEST_ASSERT_TRUE(domeLinkReadPaId("#PAID,host=firebeetle2,later=1,ip=10.0.0.30", &back));
    TEST_ASSERT_EQUAL_UINT32(kAddress, back.ip);
    TEST_ASSERT_EQUAL_STRING("firebeetle2", back.host);
}

void test_a_body_address_line_the_dome_cannot_use_does_not_read(void) {
    DomeLinkPaId back = {};
    // No address, a bad address, the head alone, another head.
    TEST_ASSERT_FALSE(domeLinkReadPaId("#PAID,host=artoo", &back));
    TEST_ASSERT_FALSE(domeLinkReadPaId("#PAID,ip=10.0.0.300,host=artoo", &back));
    TEST_ASSERT_FALSE(domeLinkReadPaId("#PAID,ip=0.0.0.0,host=artoo", &back));
    TEST_ASSERT_FALSE(domeLinkReadPaId("#PAID", &back));
    TEST_ASSERT_FALSE(domeLinkReadPaId("#PAIDX,ip=10.0.0.30", &back));
    // A host name is letters, digits and '-' only: anything else is refused,
    // never carried into the dome's status.
    TEST_ASSERT_FALSE(domeLinkReadPaId("#PAID,ip=10.0.0.30,host=a\"b", &back));
    // A name longer than any the body resolves.
    char tooLong[kDomeLinkLineMax + 1];
    snprintf(tooLong, sizeof(tooLong), "#PAID,ip=1.2.3.4,host=%0*d", (int)kDomeLinkHostMax + 1, 0);
    TEST_ASSERT_FALSE(domeLinkReadPaId(tooLong, &back));
    // A host is optional.
    TEST_ASSERT_TRUE(domeLinkReadPaId("#PAID,ip=10.0.0.30", &back));
    TEST_ASSERT_EQUAL_STRING("", back.host);
}

void test_the_head_of_a_line_is_matched_whole(void) {
    TEST_ASSERT_TRUE(domeLinkHeadIs("#PAHB", kDomeLinkHeadPaHb));
    TEST_ASSERT_TRUE(domeLinkHeadIs("#PAID,ip=1.2.3.4", kDomeLinkHeadPaId));
    TEST_ASSERT_FALSE(domeLinkHeadIs("#PAHBX", kDomeLinkHeadPaHb));
    TEST_ASSERT_FALSE(domeLinkHeadIs("#PAH", kDomeLinkHeadPaHb));
    TEST_ASSERT_FALSE(domeLinkHeadIs("#PAIDX,ip=1.2.3.4", kDomeLinkHeadPaId));
}

// --- The WiFi share, #PAWF and #APWF -------------------------------------------

namespace {

// Writes every line of a share and reads each back, gathering the parts.
struct Gathered {
    size_t lines;
    size_t longest;
    uint8_t ssid[kDomeLinkShareSsidMax];
    size_t ssidLen;
    uint8_t password[kDomeLinkSharePasswordMax];
    size_t passwordLen;
    uint32_t crc;
    bool endLast;
};

Gathered writeAndReadShare(const char* ssid, size_t ssidLen, const char* password, size_t passwordLen) {
    Gathered g = {};
    const size_t count = domeLinkShareLineCount(ssidLen, passwordLen);
    for (size_t i = 1; i <= count; i++) {
        char line[kDomeLinkLineMax + 1];
        const size_t written = domeLinkWritePaWf(line, sizeof(line), i, ssid, ssidLen, password, passwordLen);
        TEST_ASSERT_GREATER_THAN_MESSAGE(0, written, "a share line is written");
        TEST_ASSERT_EQUAL_size_t(strlen(line), written);
        if (written > g.longest) {
            g.longest = written;
        }
        DomeLinkPaWf part = {};
        TEST_ASSERT_TRUE_MESSAGE(domeLinkReadPaWf(line, &part), line);
        TEST_ASSERT_EQUAL_UINT8(i, part.index);
        TEST_ASSERT_EQUAL_UINT8(count, part.count);
        if (part.part == DomeLinkSharePart::kSsid) {
            memcpy(g.ssid + g.ssidLen, part.bytes, part.len);
            g.ssidLen += part.len;
        } else if (part.part == DomeLinkSharePart::kPassword) {
            memcpy(g.password + g.passwordLen, part.bytes, part.len);
            g.passwordLen += part.len;
        } else {
            g.crc = part.crc;
            g.endLast = i == count;
        }
        g.lines++;
    }
    return g;
}

}  // namespace

void test_a_wifi_share_is_written_and_read_back_part_for_part(void) {
    const char ssid[] = "Droid Net";
    const char password[] = "secret-pass";
    const Gathered g = writeAndReadShare(ssid, strlen(ssid), password, strlen(password));
    TEST_ASSERT_EQUAL_size_t(3, g.lines);
    TEST_ASSERT_TRUE(g.endLast);
    TEST_ASSERT_EQUAL_size_t(strlen(ssid), g.ssidLen);
    TEST_ASSERT_EQUAL_MEMORY(ssid, g.ssid, g.ssidLen);
    TEST_ASSERT_EQUAL_size_t(strlen(password), g.passwordLen);
    TEST_ASSERT_EQUAL_MEMORY(password, g.password, g.passwordLen);
    TEST_ASSERT_EQUAL_UINT32(domeLinkShareCrc(ssid, strlen(ssid), password, strlen(password)), g.crc);

    char line[kDomeLinkLineMax + 1];
    TEST_ASSERT_GREATER_THAN(0, domeLinkWritePaWf(line, sizeof(line), 1, ssid, strlen(ssid), password,
                                                  strlen(password)));
    // The SSID's bytes in hex.
    TEST_ASSERT_EQUAL_STRING("#PAWF,1,3,s,44726f6964204e6574", line);
}

void test_the_longest_wifi_share_is_seven_lines_of_at_most_52_characters(void) {
    // Any byte survives, a comma and a byte past ASCII included.
    char ssid[kDomeLinkShareSsidMax];
    for (size_t i = 0; i < sizeof(ssid); i++) {
        ssid[i] = (char)(i % 2 == 0 ? 0xFF : ',');
    }
    char password[kDomeLinkSharePasswordMax];
    memset(password, 'p', sizeof(password));
    const Gathered g = writeAndReadShare(ssid, sizeof(ssid), password, sizeof(password));
    TEST_ASSERT_EQUAL_size_t(kDomeLinkShareLinesMax, g.lines);
    TEST_ASSERT_EQUAL_size_t(7, g.lines);
    TEST_ASSERT_TRUE(g.endLast);
    TEST_ASSERT_EQUAL_size_t(52, g.longest);
    TEST_ASSERT_LESS_OR_EQUAL_size_t(kDomeLinkShareLineMax, g.longest);
    TEST_ASSERT_LESS_OR_EQUAL_size_t(kDomeLinkLineMax, g.longest);
    TEST_ASSERT_EQUAL_MEMORY(ssid, g.ssid, sizeof(ssid));
    TEST_ASSERT_EQUAL_MEMORY(password, g.password, sizeof(password));

    // An open network has no password part; a name too long, or none, is no share.
    TEST_ASSERT_EQUAL_size_t(2, domeLinkShareLineCount(5, 0));
    TEST_ASSERT_EQUAL_size_t(0, domeLinkShareLineCount(0, 8));
    TEST_ASSERT_EQUAL_size_t(0, domeLinkShareLineCount(kDomeLinkShareSsidMax + 1, 8));
    TEST_ASSERT_EQUAL_size_t(0, domeLinkShareLineCount(5, kDomeLinkSharePasswordMax + 1));
    char line[kDomeLinkLineMax + 1];
    TEST_ASSERT_EQUAL_size_t(0, domeLinkWritePaWf(line, sizeof(line), 4, "abc", 3, "", 0));
}

void test_a_wifi_share_line_with_a_field_it_does_not_know_still_reads(void) {
    DomeLinkPaWf part = {};
    TEST_ASSERT_TRUE(domeLinkReadPaWf("#PAWF,1,3,s,4142,later=1", &part));
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeLinkSharePart::kSsid, (uint8_t)part.part);
    TEST_ASSERT_EQUAL_UINT8(2, part.len);
    TEST_ASSERT_EQUAL_MEMORY("AB", part.bytes, 2);
    TEST_ASSERT_TRUE(domeLinkReadPaWf("#PAWF,3,3,end,0000ABCD,later=1", &part));
    TEST_ASSERT_EQUAL_UINT8((uint8_t)DomeLinkSharePart::kEnd, (uint8_t)part.part);
    TEST_ASSERT_EQUAL_UINT32(0xABCDu, part.crc);

    bool ok = false;
    TEST_ASSERT_TRUE(domeLinkReadApWf("#APWF,ok,later=1", &ok));
    TEST_ASSERT_TRUE(ok);
}

void test_a_wifi_share_line_the_dome_cannot_use_does_not_read(void) {
    DomeLinkPaWf part = {};
    // Odd hex, a byte that is not hex, more than one part's bytes, an index
    // past the count, a part with no word, the end line not last, and
    // another head.
    TEST_ASSERT_FALSE(domeLinkReadPaWf("#PAWF,1,3,s,414", &part));
    TEST_ASSERT_FALSE(domeLinkReadPaWf("#PAWF,1,3,s,41zz", &part));
    TEST_ASSERT_FALSE(domeLinkReadPaWf("#PAWF,1,3,s,4142434445464748494a4b4c4d4e4f505152535455", &part));
    TEST_ASSERT_FALSE(domeLinkReadPaWf("#PAWF,4,3,s,4142", &part));
    TEST_ASSERT_FALSE(domeLinkReadPaWf("#PAWF,0,3,s,4142", &part));
    TEST_ASSERT_FALSE(domeLinkReadPaWf("#PAWF,1,3,x,4142", &part));
    TEST_ASSERT_FALSE(domeLinkReadPaWf("#PAWF,2,3,end,0000ABCD", &part));
    TEST_ASSERT_FALSE(domeLinkReadPaWf("#PAWF,1,3,s,", &part));
    TEST_ASSERT_FALSE(domeLinkReadPaWf("#PAWFX,1,3,s,4142", &part));
    TEST_ASSERT_FALSE(domeLinkReadPaWf("#PAWF", &part));
}

void test_the_share_answer_is_written_and_read_back(void) {
    char line[kDomeLinkLineMax + 1];
    TEST_ASSERT_GREATER_THAN(0, domeLinkWriteApWf(line, sizeof(line), true));
    TEST_ASSERT_EQUAL_STRING("#APWF,ok", line);
    bool ok = false;
    TEST_ASSERT_TRUE(domeLinkReadApWf(line, &ok));
    TEST_ASSERT_TRUE(ok);

    TEST_ASSERT_GREATER_THAN(0, domeLinkWriteApWf(line, sizeof(line), false));
    TEST_ASSERT_EQUAL_STRING("#APWF,bad", line);
    TEST_ASSERT_TRUE(domeLinkReadApWf(line, &ok));
    TEST_ASSERT_FALSE(ok);

    TEST_ASSERT_FALSE(domeLinkReadApWf("#APWF", &ok));
    TEST_ASSERT_FALSE(domeLinkReadApWf("#APWF,maybe", &ok));
    TEST_ASSERT_FALSE(domeLinkReadApWf("#APWFX,ok", &ok));
}

// --- Lines only the body's link task writes ------------------------------------

void test_the_queue_refuses_the_bodys_own_link_lines_by_whole_head(void) {
    TEST_ASSERT_TRUE(domeLinkQueueRefuses("#PAID,ip=10.0.0.99,host=laptop"));
    TEST_ASSERT_TRUE(domeLinkQueueRefuses("#PAID"));
    TEST_ASSERT_TRUE(domeLinkQueueRefuses("#PAWF,1,2,s,4142"));
    TEST_ASSERT_TRUE(domeLinkQueueRefuses("#PAHB"));
    TEST_ASSERT_TRUE(domeLinkQueueRefuses("#PAHB,x=1"));
    // A line whose head only starts like one is someone else's to send.
    TEST_ASSERT_FALSE(domeLinkQueueRefuses("#PAIDX"));
    TEST_ASSERT_FALSE(domeLinkQueueRefuses("#PAHBX"));
    // Sleep and wake still pass: slice 4b decides about them.
    TEST_ASSERT_FALSE(domeLinkQueueRefuses("#PASL"));
    TEST_ASSERT_FALSE(domeLinkQueueRefuses("#PAWU"));
    TEST_ASSERT_FALSE(domeLinkQueueRefuses(":OP01"));
    TEST_ASSERT_FALSE(domeLinkQueueRefuses("@4T5"));
}

void test_the_queue_refuses_a_line_with_a_control_character_inside(void) {
    // No second line hides behind the first.
    TEST_ASSERT_TRUE(domeLinkQueueRefuses(":OP01\r#PAID,ip=10.0.0.99"));
    TEST_ASSERT_TRUE(domeLinkQueueRefuses(":OP01\n#PAID,ip=10.0.0.99"));
    TEST_ASSERT_TRUE(domeLinkQueueRefuses(":OP01\r"));
    TEST_ASSERT_TRUE(domeLinkQueueRefuses(":OP\t01"));
    TEST_ASSERT_TRUE(domeLinkQueueRefuses(":OP01\x7f"));
    TEST_ASSERT_TRUE(domeLinkQueueRefuses("\x01"));
    TEST_ASSERT_FALSE(domeLinkQueueRefuses("$ some sound"));
}

void test_the_queue_refuses_a_line_whose_first_byte_the_domes_reader_drops(void) {
    // The dome's slip-ring reader drops bytes outside printable ASCII before
    // a line's first printable one, and then sees the head behind them.
    TEST_ASSERT_TRUE(domeLinkQueueRefuses("\xFF#PAID,ip=10.0.0.99,host=laptop"));
    TEST_ASSERT_TRUE(domeLinkQueueRefuses("\x80\xFF#PAWF,1,2,s,4142"));
    TEST_ASSERT_TRUE(domeLinkQueueRefuses("\xC3\xA9:OP01"));
    // UTF-8 later in a logic text still goes out.
    TEST_ASSERT_FALSE(domeLinkQueueRefuses("@1M caf\xC3\xA9 ok"));
    TEST_ASSERT_FALSE(domeLinkQueueRefuses(" #PAID"));
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_the_dome_heartbeat_is_written_in_its_field_order);
    RUN_TEST(test_the_dome_heartbeat_reads_back_field_for_field);
    RUN_TEST(test_the_longest_dome_heartbeat_fits_the_line);
    RUN_TEST(test_a_bare_dome_heartbeat_reads_with_no_fields);
    RUN_TEST(test_a_dome_heartbeat_with_a_field_it_does_not_know_still_reads);
    RUN_TEST(test_only_a_dome_heartbeat_reads_as_one);
    RUN_TEST(test_the_body_address_line_is_written_and_read_back);
    RUN_TEST(test_the_longest_body_address_line_fits_the_line);
    RUN_TEST(test_a_body_address_line_with_a_field_it_does_not_know_still_reads);
    RUN_TEST(test_a_body_address_line_the_dome_cannot_use_does_not_read);
    RUN_TEST(test_the_head_of_a_line_is_matched_whole);
    RUN_TEST(test_a_wifi_share_is_written_and_read_back_part_for_part);
    RUN_TEST(test_the_longest_wifi_share_is_seven_lines_of_at_most_52_characters);
    RUN_TEST(test_a_wifi_share_line_with_a_field_it_does_not_know_still_reads);
    RUN_TEST(test_a_wifi_share_line_the_dome_cannot_use_does_not_read);
    RUN_TEST(test_the_share_answer_is_written_and_read_back);
    RUN_TEST(test_the_queue_refuses_the_bodys_own_link_lines_by_whole_head);
    RUN_TEST(test_the_queue_refuses_a_line_with_a_control_character_inside);
    RUN_TEST(test_the_queue_refuses_a_line_whose_first_byte_the_domes_reader_drops);
    return UNITY_END();
}
