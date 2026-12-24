#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include <unity.h>

#include "common.h"
#include "crsf_protocol.h"
#include "rx-serial/SerialFeetechSTS.h"

struct MockRxConfig
{
    uint8_t stsServoCount = 1;
    uint8_t GetStsServoCount() const { return stsServoCount; }
    void SetStsServoCount(uint8_t count) { stsServoCount = constrain(count, 1, 16); }
} config;

// Receiver serial implementations live in the application source tree, which
// PlatformIO does not link into individual native test programs by default.
using std::min;
#include "../../src/rx-serial/SerialIO.cpp"
#include "../../src/rx-serial/SerialFeetechSTS.cpp"

static_assert(PROTOCOL_FEETECH_STS == 11, "Unexpected Feetech STS protocol value");
static_assert(PROTOCOL_FEETECH_STS < 16, "Feetech STS protocol does not fit persisted 4-bit storage");
#if defined(PLATFORM_ESP32) || defined(TARGET_NATIVE)
static_assert(PROTOCOL_SERIAL1_FEETECH_STS == 13, "Unexpected secondary Feetech STS protocol value");
static_assert(PROTOCOL_SERIAL1_FEETECH_STS < 16, "Secondary Feetech STS protocol does not fit persisted 4-bit storage");
#endif

namespace
{
class MockStream : public Stream
{
public:
    int available() override { return static_cast<int>(input.size() - readPosition); }
    int read() override { return readPosition < input.size() ? input[readPosition++] : -1; }
    int peek() override { return readPosition < input.size() ? input[readPosition] : -1; }
    void flush() override {}

    size_t write(uint8_t value) override
    {
        output.push_back(value);
        return 1;
    }

    size_t write(const uint8_t *data, size_t length) override
    {
        output.insert(output.end(), data, data + length);
        return length;
    }

    std::vector<uint8_t> input;
    std::vector<uint8_t> output;

private:
    size_t readPosition = 0;
};

uint8_t stsChecksum(const uint8_t *data, size_t len)
{
    uint8_t sum = 0;
    for (size_t i = 0; i < len; ++i)
    {
        sum += data[i];
    }
    return static_cast<uint8_t>(~sum);
}

struct Fixture
{
    Fixture()
        : serial(output, input, -1, 1)
    {
    }

    MockStream output;
    MockStream input;
    SerialFeetechSTS serial;
};
} // namespace

void test_single_servo_write_data_encodes_center_min_max()
{
    config.SetStsServoCount(1);
    Fixture fixture;
    uint32_t channels[16] = {0};

    // Consume the one-time startup torque enable packet (>150ms)
    nativeClockMs() += 200;
    channels[0] = CRSF_CHANNEL_VALUE_MID;
    fixture.serial.sendRCFrame(true, false, channels);
    usleep(1000);
    fixture.serial.sendQueuedData(64);
    fixture.output.output.clear();

    // 1. Center stick (992) -> 2048 (0x0800) via 9-byte WRITE_DATA (0x03)
    channels[0] = CRSF_CHANNEL_VALUE_MID;
    fixture.serial.sendRCFrame(true, false, channels);
    TEST_ASSERT_EQUAL_UINT32(9, fixture.output.output.size());
    TEST_ASSERT_EQUAL_HEX8(0xFF, fixture.output.output[0]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, fixture.output.output[1]);
    TEST_ASSERT_EQUAL_HEX8(0x01, fixture.output.output[2]); // ID 1
    TEST_ASSERT_EQUAL_HEX8(0x05, fixture.output.output[3]); // Length
    TEST_ASSERT_EQUAL_HEX8(0x03, fixture.output.output[4]); // INST_WRITE
    TEST_ASSERT_EQUAL_HEX8(0x2A, fixture.output.output[5]); // REG_GOAL_POS
    uint16_t decodedCenter = fixture.output.output[6] | (fixture.output.output[7] << 8);
    TEST_ASSERT_UINT16_WITHIN(1, 2048, decodedCenter);
    TEST_ASSERT_EQUAL_HEX8(stsChecksum(&fixture.output.output[2], 6), fixture.output.output[8]);

    usleep(1000);
    fixture.serial.sendQueuedData(64);
    fixture.output.output.clear();

    // 2. Min stick (172) -> STS_POS_MIN (1536 = 0x0600)
    channels[0] = CRSF_CHANNEL_VALUE_1000;
    fixture.serial.sendRCFrame(true, false, channels);
    TEST_ASSERT_EQUAL_UINT32(9, fixture.output.output.size());
    uint16_t decodedMin = fixture.output.output[6] | (fixture.output.output[7] << 8);
    TEST_ASSERT_EQUAL_UINT16(STS_POS_MIN, decodedMin);
    TEST_ASSERT_EQUAL_HEX8(stsChecksum(&fixture.output.output[2], 6), fixture.output.output[8]);

    usleep(1000);
    fixture.serial.sendQueuedData(64);
    fixture.output.output.clear();

    // 3. Max stick (1811) -> STS_POS_MAX (2560 = 0x0A00)
    channels[0] = CRSF_CHANNEL_VALUE_2000;
    fixture.serial.sendRCFrame(true, false, channels);
    TEST_ASSERT_EQUAL_UINT32(9, fixture.output.output.size());
    uint16_t decodedMax = fixture.output.output[6] | (fixture.output.output[7] << 8);
    TEST_ASSERT_EQUAL_UINT16(STS_POS_MAX, decodedMax);
    TEST_ASSERT_EQUAL_HEX8(stsChecksum(&fixture.output.output[2], 6), fixture.output.output[8]);
}

void test_sixteen_servos_sync_write_encodes_all_channels()
{
    config.SetStsServoCount(16);
    Fixture fixture;
    uint32_t channels[16];
    for (uint8_t i = 0; i < 16; ++i)
    {
        channels[i] = (i == 0) ? CRSF_CHANNEL_VALUE_1000
                    : (i == 15) ? CRSF_CHANNEL_VALUE_2000
                                : CRSF_CHANNEL_VALUE_MID;
    }

    // Consume startup torque packet
    nativeClockMs() += 200;
    fixture.serial.sendRCFrame(true, false, channels);
    usleep(1000); // 1000 us > max txCompleteDeadlineUs (~640 us)
    fixture.serial.sendQueuedData(64);
    fixture.output.output.clear();

    // Send 16-servo SYNC_WRITE packet -> 7 header + 16*3 data + 1 checksum = 56 bytes
    fixture.serial.sendRCFrame(true, false, channels);
    TEST_ASSERT_EQUAL_UINT32(56, fixture.output.output.size());
    TEST_ASSERT_EQUAL_HEX8(0xFF, fixture.output.output[0]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, fixture.output.output[1]);
    TEST_ASSERT_EQUAL_HEX8(0xFE, fixture.output.output[2]); // Broadcast ID
    TEST_ASSERT_EQUAL_HEX8(52,   fixture.output.output[3]); // Length = 2 + 16*3 + 2
    TEST_ASSERT_EQUAL_HEX8(0x83, fixture.output.output[4]); // INST_SYNC_WRITE
    TEST_ASSERT_EQUAL_HEX8(0x2A, fixture.output.output[5]); // REG_GOAL_POS
    TEST_ASSERT_EQUAL_HEX8(0x02, fixture.output.output[6]); // 2 bytes per servo

    // Servo ID 1 (min -> STS_POS_MIN = 1536)
    TEST_ASSERT_EQUAL_HEX8(1, fixture.output.output[7]);
    TEST_ASSERT_EQUAL_UINT16(STS_POS_MIN, fixture.output.output[8] | (fixture.output.output[9] << 8));

    // Servo ID 16 (max -> STS_POS_MAX = 2560)
    const size_t lastOffset = 7 + 15 * 3;
    TEST_ASSERT_EQUAL_HEX8(16, fixture.output.output[lastOffset]);
    TEST_ASSERT_EQUAL_UINT16(STS_POS_MAX, fixture.output.output[lastOffset + 1] | (fixture.output.output[lastOffset + 2] << 8));

    // Checksum at byte 55
    TEST_ASSERT_EQUAL_HEX8(stsChecksum(&fixture.output.output[2], 53), fixture.output.output[55]);
}

void test_bus_returns_to_idle_without_telemetry_polling()
{
    config.SetStsServoCount(1);
    Fixture fixture;
    uint32_t channels[16] = {CRSF_CHANNEL_VALUE_MID};

    // Consume startup torque packet
    nativeClockMs() += 200;
    fixture.serial.sendRCFrame(true, false, channels);
    usleep(1000);
    fixture.serial.sendQueuedData(64);
    fixture.output.output.clear();

    // 1 servo -> only 9-byte WRITE_DATA sent, no telemetry READ appended
    fixture.serial.sendRCFrame(true, false, channels);
    usleep(1000);
    fixture.serial.sendQueuedData(64);
    TEST_ASSERT_EQUAL_UINT32(9, fixture.output.output.size());
    fixture.output.output.clear();

    // Switch dynamically to 16 servos -> only 56-byte SYNC_WRITE sent
    config.SetStsServoCount(16);
    fixture.serial.sendRCFrame(true, false, channels);
    usleep(1000);
    fixture.serial.sendQueuedData(64);
    TEST_ASSERT_EQUAL_UINT32(56, fixture.output.output.size());
}

void setUp()
{
    config.SetStsServoCount(1);
    nativeClockMs() = 0;
}

void tearDown()
{
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_single_servo_write_data_encodes_center_min_max);
    RUN_TEST(test_sixteen_servos_sync_write_encodes_all_channels);
    RUN_TEST(test_bus_returns_to_idle_without_telemetry_polling);
    return UNITY_END();
}
