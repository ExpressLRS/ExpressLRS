#include <cstdint>
#include <cstdlib>
#include <algorithm>
#include <vector>
#include <unity.h>
#include "FIFO.h"
#include "msp.h"
#include "MspStreamFilter.h"

typedef std::vector<uint8_t> bytes;

static uint8_t crc8(const uint8_t *d, size_t n)
{
    uint8_t crc = 0;
    while (n--) { crc ^= *d++; for (int i = 0; i < 8; ++i) crc = (crc & 0x80) ? (crc << 1) ^ 0xD5 : crc << 1; }
    return crc;
}

// MAVLink 2 (signed or not) or MAVLink 1 message, the filter does not look at the checksum and signature
static bytes mavlink(const bytes &payload, uint8_t magic = 0xFD, bool sign = false)
{
    bytes m = {magic, (uint8_t)payload.size()};
    if (magic == 0xFD) { m.push_back(sign ? 1 : 0); m.push_back(0); }
    m.push_back(7); m.push_back(255); m.push_back(190);
    m.push_back(126); if (magic == 0xFD) { m.push_back(0); m.push_back(0); }
    m.insert(m.end(), payload.begin(), payload.end());
    m.push_back(0x55); m.push_back('$');         // a checksum that looks like the start of an MSP packet
    if (sign) for (int i = 0; i < 13; ++i) m.push_back('$');
    return m;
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
        bytes payload;
        for (int k = rand() % 256; k > 0; --k) payload.push_back(rand());
        const bytes mav = mavlink(payload, rand() % 2 ? 0xFD : 0xFE);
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
        MspStreamFilter f; bytes version = msp(0x0010, 0); version[6] = 16; version.resize(25, 0x11); bytes cut(version.begin(), version.begin() + cutLen);
        bytes mav; for (int i = 0; i < 80; ++i) mav.push_back(i + 0x80);
        bytes in = cut; append(in, msp(0x0383, 6)); append(in, mav);
        bytes expected = cut; append(expected, mav);
        assertSame(expected, run(f, in, true));
    }
}

void test_msp_inside_mavlink_is_kept()
{
    // SERIAL_CONTROL, TUNNEL... can carry MSP for a device on the aircraft, at any place in the message
    const bytes request = msp(0x0010, 0), ptr = msp(0x0383, 6);
    for (int kind = 0; kind < 3; ++kind)
        for (int before = 0; before <= 60; ++before)
        {
            bytes payload(before, '$'); append(payload, request); payload.resize(before + 10 + before % 7, 0);
            const bytes mav = mavlink(payload, kind ? 0xFD : 0xFE, kind == 2);
            MspStreamFilter f;
            assertSame(bytes(), run(f, ptr));
            assertSame(mav, run(f, mav));       // whole, and nothing held back
            assertSame(bytes(), run(f, ptr));   // a packet right behind it is still removed
            assertSame(mavlink(bytes(), kind ? 0xFD : 0xFE), run(f, mavlink(bytes(), kind ? 0xFD : 0xFE)));
            assertSame(bytes(), run(f, ptr));
        }
}

void test_idle_ends_a_cut_off_packet()
{
    FIFO<1024> fifo; MspStreamFilter f; const bytes ptr = msp(0x0383, 6);
    // MAVLink: the next packet from the backpack must not be taken for the rest of the message
    const bytes mav = mavlink(bytes(100, 0x55));
    f.push(fifo, mav.data(), 50, 1000);
    f.idle(fifo, 1000 + MspStreamFilter::IDLE_MS + 1);
    f.push(fifo, ptr.data(), ptr.size(), 1020);
    TEST_ASSERT_EQUAL(50, fifo.size());
    // MSP: passed on, but not before the time is up
    f.push(fifo, ptr.data(), 5, 2000);
    f.idle(fifo, 2000 + MspStreamFilter::IDLE_MS);
    TEST_ASSERT_EQUAL(50, fifo.size());
    TEST_ASSERT_EQUAL(1024 - 50 - 5, f.room(fifo));
    f.idle(fifo, 2000 + MspStreamFilter::IDLE_MS + 1);
    TEST_ASSERT_EQUAL(55, fifo.size());
    // Never more than what fits, that would flush the FIFO
    f.push(fifo, ptr.data(), 5, 3000);
    while (fifo.free() > 4) fifo.push(0);
    TEST_ASSERT_EQUAL(0, f.room(fifo));
    f.idle(fifo, 4000);
    TEST_ASSERT_EQUAL(1020, fifo.size());
    TEST_ASSERT_EQUAL(5, f.held());
}

// The path of the backpack data in HandleUARTin() at 333 Full in MAVLink mode, with the real filter, FIFO and MSP
// parser: a 256 byte serial buffer in front, and 10 uplink bytes in every 4th packet behind, 10% of them lost.
// Returns the percentage of head tracking packets that get parsed, and compares the uplink with the MAVLink sent.
static double headTrackingReceived(bool filtered)
{
    FIFO<1024> fifo; MspStreamFilter filter; static MSP parser;
    parser.markPacketReceived();
    bytes uart, sentMavlink, uplink; int sent = 0, received = 0, sending = 0, slots = 0;
    const bytes ptr = msp(0x0383, 6);
    bytes payload(20, 0x55); append(payload, msp(0x0010, 0));
    bytes mav = mavlink(payload); mav.back() = 0x55;
    for (uint32_t now = 0; now < 120000; ++now)
    {
        const bool stop = now >= 118000;    // let the uplink finish
        if (!stop && now % 20 == 0) { ++sent; if (uart.size() + ptr.size() <= 256) append(uart, ptr); }
        if (!stop && now % 250 == 7 && uart.size() + mav.size() <= 256) { append(uart, mav); append(sentMavlink, mav); }

        const uint16_t size = std::min<size_t>(filtered ? filter.room(fifo) : fifo.free(), uart.size());
        if (size)
        {
            if (filtered) filter.push(fifo, uart.data(), size, now);
            else fifo.atomicPushBytes(uart.data(), size);
            for (uint16_t i = 0; i < size; ++i)
                if (parser.processReceivedByte(uart[i]))
                {
                    if (parser.getReceivedPacket()->function == 0x0383) ++received;
                    parser.markPacketReceived();
                }
            uart.erase(uart.begin(), uart.begin() + size);
        }
        if (filtered && uart.empty()) filter.idle(fifo, now);

        if (sending <= 0 && fifo.size())
        {
            uint8_t out[62]; const uint16_t n = std::min<uint16_t>(sizeof(out), fifo.size());
            fifo.popBytes(out, n); uplink.insert(uplink.end(), out, out + n);
            sending = n + 2;
        }
        if (now % 12 == 0 && ++slots % 10) sending -= 10;
    }
    if (filtered) assertSame(sentMavlink, uplink);
    return 100.0 * received / sent;
}

void test_head_tracking_no_longer_stalls()
{
    TEST_ASSERT_TRUE(headTrackingReceived(false) < 95);
    TEST_ASSERT_TRUE(headTrackingReceived(true) == 100);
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
    RUN_TEST(test_msp_inside_mavlink_is_kept);
    RUN_TEST(test_idle_ends_a_cut_off_packet);
    RUN_TEST(test_head_tracking_no_longer_stalls);
    return UNITY_END();
}
