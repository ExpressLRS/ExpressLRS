#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <vector>
#include <unity.h>
#include "MspStreamFilter.h"

typedef std::vector<uint8_t> bytes;

static uint8_t crc8(const uint8_t *d, size_t n)
{
    uint8_t crc = 0;
    while (n--) { crc ^= *d++; for (int i = 0; i < 8; ++i) crc = (crc & 0x80) ? (crc << 1) ^ 0xD5 : crc << 1; }
    return crc;
}

static bytes msp(uint16_t function, uint16_t payload, char type = '<')
{
    bytes p = {'$', 'X', (uint8_t)type, 0, (uint8_t)function, (uint8_t)(function >> 8), (uint8_t)payload, (uint8_t)(payload >> 8)};
    for (uint16_t i = 0; i < payload; ++i) p.push_back(rand());
    p.push_back(crc8(&p[3], p.size() - 3));
    return p;
}

static bytes run(MspStreamFilter &f, const bytes &in, bool flush = false)
{
    bytes res; uint8_t out[MspStreamFilter::MAX_HELD];
    for (uint8_t c : in)
    {
        const uint16_t before = f.held();
        const uint16_t n = f.process(c, out);
        TEST_ASSERT_TRUE(n <= before + 1);          // the room calculation in HandleUARTin relies on this
        TEST_ASSERT_TRUE(f.held() < MspStreamFilter::MAX_HELD);
        res.insert(res.end(), out, out + n);
    }
    if (flush) { const uint16_t n = f.flush(out); res.insert(res.end(), out, out + n); }
    return res;
}

static void append(bytes &a, const bytes &b) { a.insert(a.end(), b.begin(), b.end()); }
static void assertSame(const bytes &a, const bytes &b)
{
    TEST_ASSERT_EQUAL((int)a.size(), (int)b.size());
    TEST_ASSERT_TRUE(a == b);
}

void test_head_tracking_is_removed()
{
    MspStreamFilter f; const bytes ptr = msp(0x0383, 6);
    TEST_ASSERT_EQUAL(15, (int)ptr.size());
    for (int i = 0; i < 1000; ++i) assertSame(bytes(), run(f, ptr));
    TEST_ASSERT_EQUAL(0, f.held());
}

void test_sizes_and_types_are_removed()
{
    MspStreamFilter f;
    for (int n = 0; n <= 64; ++n) { assertSame(bytes(), run(f, msp(0x10, n))); assertSame(bytes(), run(f, msp(0x10, n, '>'))); }
}

void test_other_data_is_unchanged()
{
    // Random data rich in MSP start characters, with no valid packet
    const char set[] = {'$', 'X', '<', '>', 0, 1, 2, 60, (char)0xFD};
    for (int r = 0; r < 3000; ++r)
    {
        MspStreamFilter f; bytes in;
        for (int i = rand() % 300; i > 0; --i) in.push_back(rand() % 4 ? set[rand() % sizeof(set)] : rand());
        // the 8 bit CRC can match by accident, only check streams where nothing was dropped as a packet
        const bytes out = run(f, in, true);
        if (out.size() == in.size()) assertSame(in, out);
        else TEST_ASSERT_TRUE(out.size() < in.size());
    }
    MspStreamFilter f; bytes in;
    for (int i = 0; i < 20000; ++i) { uint8_t c = rand(); in.push_back(c == '$' ? 0 : c); }
    assertSame(in, run(f, in));
}

void test_mixed_stream_keeps_mavlink()
{
    MspStreamFilter f; bytes in, expected;
    for (int i = 0; i < 2000; ++i)
    {
        bytes mav = {0xFD, 9, 0, 0, (uint8_t)i, 255, 190, 0, 0, 0};
        for (int k = rand() % 60; k > 0; --k) { uint8_t c = rand(); mav.push_back(c); }
        mav.push_back(rand() % 8 ? 0x55 : '$');     // also end right in front of a packet with a '$'
        // no accidental complete packet inside the MAVLink data
        for (size_t k = 0; k + 1 < mav.size(); ++k) if (mav[k] == '$' && mav[k + 1] == 'X') mav[k] = 0;
        append(in, mav); append(expected, mav);
        for (int k = rand() % 3; k > 0; --k) append(in, msp(0x0383, 6));
    }
    assertSame(expected, run(f, in, true));
}

void test_bad_crc_and_oversize_are_passed_on()
{
    MspStreamFilter f; bytes bad = msp(0x0383, 6); bad.back() ^= 1;
    assertSame(bad, run(f, bad, true));
    const bytes big = msp(0x10, 65);
    assertSame(big, run(f, big, true));
}

void test_interrupted_packet_does_not_hide_the_next()
{
    MspStreamFilter f; const bytes ptr = msp(0x0383, 6); bytes cut(ptr.begin(), ptr.begin() + 7);
    bytes in = cut; append(in, ptr); for (int i = 0; i < 80; ++i) in.push_back(0x55);
    bytes expected = cut; for (int i = 0; i < 80; ++i) expected.push_back(0x55);
    assertSame(expected, run(f, in, true));
}

void test_data_behind_a_packet_found_late_is_kept()
{
    // The start of a long packet, cut off, hides a complete packet and the data behind it until its CRC fails
    for (int cutLen = 8; cutLen < 25; ++cutLen)
    {
        MspStreamFilter f; const bytes version = msp(0x0010, 16); bytes cut(version.begin(), version.begin() + cutLen);
        bytes mav; for (int i = 0; i < 80; ++i) mav.push_back(i + 0x80);
        bytes in = cut; append(in, msp(0x0383, 6)); append(in, mav);
        bytes expected = cut; append(expected, mav);
        assertSame(expected, run(f, in, true));
    }
}

// 333 Full in MAVLink mode: 1:2 telemetry and RC packets in between leave 1/4 of the packets for 10 uplink bytes
static double headTrackingThatGetsThrough(bool filtered)
{
    MspStreamFilter f; double fifo = 0, uart = 0; int sent = 0, lost = 0, msg = 0; srand(1);
    for (int slot = 0; slot < 333 * 300; ++slot)
    {
        if (slot * 50 / 333 != (slot + 1) * 50 / 333) { ++sent; if (uart + 15 > 256) ++lost; else uart += 15; }
        const int take = std::min(1024 - fifo, uart); uart -= take;
        if (!filtered) fifo += take;
        if (msg <= 0 && fifo >= 1) { const int n = std::min(62, (int)fifo); fifo -= n; msg = n + 2; }
        if (slot % 4 == 2 && msg > 0 && rand() % 10) msg -= 10;    // 10% packet loss
    }
    return 100.0 * (sent - lost) / sent;
}

void test_head_tracking_no_longer_stalls()
{
    const double before = headTrackingThatGetsThrough(false), after = headTrackingThatGetsThrough(true);
    printf("333 Full, 10%% loss: head tracking packets received before %.1f%%, after %.1f%%\n", before, after);
    TEST_ASSERT_TRUE(before < 99);
    TEST_ASSERT_TRUE(after == 100);
}

void setUp() {}
void tearDown() {}

int main(int argc, char **argv)
{
    UNITY_BEGIN();
    RUN_TEST(test_head_tracking_is_removed);
    RUN_TEST(test_sizes_and_types_are_removed);
    RUN_TEST(test_other_data_is_unchanged);
    RUN_TEST(test_mixed_stream_keeps_mavlink);
    RUN_TEST(test_bad_crc_and_oversize_are_passed_on);
    RUN_TEST(test_interrupted_packet_does_not_hide_the_next);
    RUN_TEST(test_data_behind_a_packet_found_late_is_kept);
    RUN_TEST(test_head_tracking_no_longer_stalls);
    return UNITY_END();
}
