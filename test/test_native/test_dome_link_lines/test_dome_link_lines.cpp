// =============================================================================
// test/test_native/test_dome_link_lines/test_dome_link_lines.cpp
//
// The one definition of the protoR2link lines with fields
// (include/dome_link_lines.h), compiled into both firmwares: each line is
// written and read back field for field, the longest of each fits the
// 63-character line, and a line with a field this reader does not know still
// reads.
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
    return UNITY_END();
}
