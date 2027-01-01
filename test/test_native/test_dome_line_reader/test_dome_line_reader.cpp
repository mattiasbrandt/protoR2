// =============================================================================
// test/test_native/test_dome_line_reader/test_dome_line_reader.cpp
//
// The dome's line readers (astropixels/src/link/line_reader.h), pure: every
// entrance takes up to 63 characters and drops a longer line whole, counted;
// CR, LF and CRLF end a line; a UDP packet carries several lines; an empty
// line is no line; USB hands on MarcDuino lines only, and never the half line
// the port holds at power-on.
// =============================================================================
#include <unity.h>

#include <stdio.h>
#include <string.h>

#include "../../../astropixels/src/link/line_reader.h"

namespace {

struct Collected {
    char lines[8][kDomeLineMax + 1];
    size_t count;
};

void collect(const char* line, void* ctx) {
    Collected* c = static_cast<Collected*>(ctx);
    if (c->count < 8) {
        strcpy(c->lines[c->count], line);
    }
    c->count++;
}

// Feeds len bytes to a stream reader; every line it ends goes to out, and
// every line it refuses is counted in *refused when given.
uint32_t feedBytes(DomeLineReader& reader, const char* bytes, size_t len, Collected* out,
                   uint32_t* refused = nullptr) {
    uint32_t overflows = 0;
    for (size_t i = 0; i < len; i++) {
        switch (domeLineReaderPut(reader, bytes[i])) {
            case DomeLineFeed::kLine:
                collect(reader.line, out);
                break;
            case DomeLineFeed::kOverflow:
                overflows++;
                break;
            case DomeLineFeed::kRefused:
                if (refused != nullptr) {
                    (*refused)++;
                }
                break;
            case DomeLineFeed::kNone:
                break;
        }
    }
    return overflows;
}

uint32_t feed(DomeLineReader& reader, const char* text, Collected* out) {
    return feedBytes(reader, text, strlen(text), out);
}

void fill(char* out, char c, size_t n) {
    memset(out, c, n);
    out[n] = '\0';
}

}  // namespace

void setUp(void) {
}

void tearDown(void) {
}

void test_63_characters_are_taken_and_64_are_dropped_whole_and_counted(void) {
    char text[200];
    char longest[kDomeLineMax + 1];
    fill(longest, 'a', kDomeLineMax);
    char overlong[kDomeLineMax + 2];
    fill(overlong, 'b', kDomeLineMax + 1);

    DomeLineReader reader = {};
    Collected got = {};
    snprintf(text, sizeof(text), "%s\r%s\r:OP01\r", longest, overlong);
    TEST_ASSERT_EQUAL_UINT32(1, feed(reader, text, &got));
    TEST_ASSERT_EQUAL_size_t(2, got.count);
    TEST_ASSERT_EQUAL_STRING(longest, got.lines[0]);
    // The overlong line is gone whole: no start of it runs, and the next line
    // reads clean.
    TEST_ASSERT_EQUAL_STRING(":OP01", got.lines[1]);
}

void test_a_line_far_past_the_limit_counts_once(void) {
    char overlong[300];
    fill(overlong, 'c', sizeof(overlong) - 1);
    DomeLineReader reader = {};
    Collected got = {};
    TEST_ASSERT_EQUAL_UINT32(0, feed(reader, overlong, &got));
    TEST_ASSERT_EQUAL_UINT32(1, feed(reader, "\n", &got));
    TEST_ASSERT_EQUAL_size_t(0, got.count);
}

void test_cr_lf_and_crlf_each_end_one_line(void) {
    DomeLineReader reader = {};
    Collected got = {};
    TEST_ASSERT_EQUAL_UINT32(0, feed(reader, "#PAHB\r:OP01\n:CL01\r\n:SE00\n\r", &got));
    TEST_ASSERT_EQUAL_size_t(4, got.count);
    TEST_ASSERT_EQUAL_STRING("#PAHB", got.lines[0]);
    TEST_ASSERT_EQUAL_STRING(":OP01", got.lines[1]);
    TEST_ASSERT_EQUAL_STRING(":CL01", got.lines[2]);
    TEST_ASSERT_EQUAL_STRING(":SE00", got.lines[3]);
}

void test_an_empty_line_is_no_line(void) {
    DomeLineReader reader = {};
    Collected got = {};
    TEST_ASSERT_EQUAL_UINT32(0, feed(reader, "\r\n\r\n\n\r", &got));
    TEST_ASSERT_EQUAL_size_t(0, got.count);

    Collected packet = {};
    const char empty[] = "\r\n";
    TEST_ASSERT_EQUAL_UINT32(0, domeLinePacketSplit((const uint8_t*)empty, 2, false, collect, &packet));
    TEST_ASSERT_EQUAL_UINT32(0, domeLinePacketSplit((const uint8_t*)empty, 0, false, collect, &packet));
    TEST_ASSERT_EQUAL_size_t(0, packet.count);
}

void test_a_packet_carries_several_lines_split_at_nul_cr_or_lf(void) {
    const uint8_t packet[] = {'#', 'P', 'A', 'H', 'B', '\r', ':', 'O', 'P', '0', '1', '\0',
                              ':', 'C', 'L', '0', '1', '\n', ':', 'S', 'E', '0', '0'};
    Collected got = {};
    TEST_ASSERT_EQUAL_UINT32(0, domeLinePacketSplit(packet, sizeof(packet), false, collect, &got));
    TEST_ASSERT_EQUAL_size_t(4, got.count);
    TEST_ASSERT_EQUAL_STRING("#PAHB", got.lines[0]);
    TEST_ASSERT_EQUAL_STRING(":OP01", got.lines[1]);
    TEST_ASSERT_EQUAL_STRING(":CL01", got.lines[2]);
    // The end of the packet ends its last line.
    TEST_ASSERT_EQUAL_STRING(":SE00", got.lines[3]);
}

void test_a_packet_over_64_bytes_keeps_its_short_lines_and_drops_a_long_one(void) {
    // Two lines of 40: 82 bytes, both read.
    char text[200];
    char forty[41];
    fill(forty, 'd', 40);
    snprintf(text, sizeof(text), "%s\r%s\r", forty, forty);
    Collected got = {};
    TEST_ASSERT_EQUAL_UINT32(0, domeLinePacketSplit((const uint8_t*)text, strlen(text), false, collect, &got));
    TEST_ASSERT_EQUAL_size_t(2, got.count);
    TEST_ASSERT_EQUAL_STRING(forty, got.lines[0]);
    TEST_ASSERT_EQUAL_STRING(forty, got.lines[1]);

    // One line of 80: dropped whole, counted once, nothing of it handed on.
    char eighty[81];
    fill(eighty, 'e', 80);
    Collected none = {};
    TEST_ASSERT_EQUAL_UINT32(1, domeLinePacketSplit((const uint8_t*)eighty, 80, false, collect, &none));
    TEST_ASSERT_EQUAL_size_t(0, none.count);
}

void test_a_packet_the_socket_may_have_cut_drops_its_unended_last_line(void) {
    // The receive buffer was filled: its last line may be the start of a
    // longer one, so only lines that ended inside it are handed on.
    const char text[] = "#PAHB\r:OP0";
    Collected got = {};
    TEST_ASSERT_EQUAL_UINT32(1, domeLinePacketSplit((const uint8_t*)text, strlen(text), true, collect, &got));
    TEST_ASSERT_EQUAL_size_t(1, got.count);
    TEST_ASSERT_EQUAL_STRING("#PAHB", got.lines[0]);

    // A filled buffer that ends on a line end lost nothing.
    const char ended[] = "#PAHB\r:OP01\r";
    Collected both = {};
    TEST_ASSERT_EQUAL_UINT32(0,
                             domeLinePacketSplit((const uint8_t*)ended, strlen(ended), true, collect, &both));
    TEST_ASSERT_EQUAL_size_t(2, both.count);
}

void test_usb_drops_the_half_line_it_holds_at_power_on(void) {
    DomeLineReader reader = {};
    domeLineReaderStartMidLine(reader);
    Collected got = {};
    // Whatever arrived before the first line end is not a line the builder
    // sent: it is dropped, and not counted as too long.
    TEST_ASSERT_EQUAL_UINT32(0, feed(reader, "\x80\x13OP01\r:OP02\r", &got));
    TEST_ASSERT_EQUAL_size_t(1, got.count);
    TEST_ASSERT_EQUAL_STRING(":OP02", got.lines[0]);
}

void test_usb_takes_marcduino_lines_only(void) {
    const char* taken[] = {":OP01", "#PAHB", "$S", "@0T1", "*ON00", "%T52", "!T3"};
    for (const char* line : taken) {
        TEST_ASSERT_TRUE_MESSAGE(domeUsbLineTaken(line), line);
    }
    const char* refused[] = {"help", "OP01", " :OP01", ":OP\x01", ":OP\x80", ""};
    for (const char* line : refused) {
        TEST_ASSERT_FALSE_MESSAGE(domeUsbLineTaken(line), line);
    }
}

void test_a_nul_inside_a_serial_or_usb_line_refuses_the_whole_line(void) {
    const char bytes[] = {'#', 'P', 'A', 'H', 'B', '\0', 'x', 'y', 'z', '\r', ':', 'O', 'P', '0', '1', '\r'};
    DomeLineReader reader = {};
    Collected got = {};
    uint32_t refused = 0;
    TEST_ASSERT_EQUAL_UINT32(0, feedBytes(reader, bytes, sizeof(bytes), &got, &refused));
    // No #PAHB runs from the start of it, and the next line reads clean.
    TEST_ASSERT_EQUAL_UINT32(1, refused);
    TEST_ASSERT_EQUAL_size_t(1, got.count);
    TEST_ASSERT_EQUAL_STRING(":OP01", got.lines[0]);
}

void test_the_slip_ring_drops_noise_before_a_line_and_still_refuses_a_nul_inside(void) {
    DomeLineReader reader = {};
    domeLineReaderDropLeadingNoise(reader);
    Collected got = {};
    uint32_t refused = 0;
    // 0xFF, NUL and a mix before #PAHB: still #PAHB.
    const char noisy[] = {'\xFF', '#', 'P', 'A', 'H', 'B', '\r', '\0', '#', 'P', 'A', 'H', 'B', '\n',
                          '\x80', '\0', '\x01', '\xFF', '#', 'P', 'A', 'H', 'B', '\r'};
    TEST_ASSERT_EQUAL_UINT32(0, feedBytes(reader, noisy, sizeof(noisy), &got, &refused));
    TEST_ASSERT_EQUAL_size_t(3, got.count);
    for (size_t i = 0; i < got.count; i++) {
        TEST_ASSERT_EQUAL_STRING("#PAHB", got.lines[i]);
    }
    TEST_ASSERT_EQUAL_UINT32(0, refused);

    // A NUL inside a line still refuses it.
    const char inside[] = {'#', 'P', 'A', '\0', 'H', 'B', '\r'};
    TEST_ASSERT_EQUAL_UINT32(0, feedBytes(reader, inside, sizeof(inside), &got, &refused));
    TEST_ASSERT_EQUAL_UINT32(1, refused);
    TEST_ASSERT_EQUAL_size_t(3, got.count);

    // An overlong line is still counted, and noise then CR is no line.
    char overlong[kDomeLineMax + 3];
    memset(overlong, 'o', kDomeLineMax + 1);
    overlong[kDomeLineMax + 1] = '\r';
    overlong[kDomeLineMax + 2] = '\0';
    TEST_ASSERT_EQUAL_UINT32(1, feed(reader, overlong, &got));
    const char junkOnly[] = {'\xFF', '\x01', '\r'};
    TEST_ASSERT_EQUAL_UINT32(0, feedBytes(reader, junkOnly, sizeof(junkOnly), &got, &refused));
    TEST_ASSERT_EQUAL_size_t(3, got.count);
    TEST_ASSERT_EQUAL_UINT32(1, refused);
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_63_characters_are_taken_and_64_are_dropped_whole_and_counted);
    RUN_TEST(test_a_line_far_past_the_limit_counts_once);
    RUN_TEST(test_cr_lf_and_crlf_each_end_one_line);
    RUN_TEST(test_an_empty_line_is_no_line);
    RUN_TEST(test_a_packet_carries_several_lines_split_at_nul_cr_or_lf);
    RUN_TEST(test_a_packet_over_64_bytes_keeps_its_short_lines_and_drops_a_long_one);
    RUN_TEST(test_a_packet_the_socket_may_have_cut_drops_its_unended_last_line);
    RUN_TEST(test_usb_drops_the_half_line_it_holds_at_power_on);
    RUN_TEST(test_usb_takes_marcduino_lines_only);
    RUN_TEST(test_a_nul_inside_a_serial_or_usb_line_refuses_the_whole_line);
    RUN_TEST(test_the_slip_ring_drops_noise_before_a_line_and_still_refuses_a_nul_inside);
    return UNITY_END();
}
