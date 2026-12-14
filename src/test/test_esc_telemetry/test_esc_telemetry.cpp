#include <cstdint>
#include <vector>

#include <unity.h>

#include "CRSFRouter.h"
#include "rx-serial/SerialEscTelemetry.h"

CRSFRouter crsfRouter;
bool crsfBatterySensorDetected = false;

// Receiver serial implementations live in the application source tree, which
// PlatformIO does not link into individual native test programs by default.
#include "../../src/rx-serial/SerialIO.cpp"
#include "../../src/rx-serial/SerialEscTelemetry.cpp"

namespace
{
class MockStream : public Stream
{
public:
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override {}
    size_t write(uint8_t) override { return 1; }
    size_t write(const uint8_t *, size_t length) override { return length; }
};

class MockConnector : public CRSFConnector
{
public:
    MockConnector()
    {
        addDevice(CRSF_ADDRESS_RADIO_TRANSMITTER);
    }

    void forwardMessage(const crsf_header_t *message) override
    {
        const uint8_t *bytes = reinterpret_cast<const uint8_t *>(message);
        frames.emplace_back(bytes, bytes + message->frame_size + CRSF_FRAME_NOT_COUNTED_BYTES);
    }

    std::vector<std::vector<uint8_t>> frames;
};

class TestEscTelemetry : public SerialEscTelemetry
{
public:
    TestEscTelemetry(Stream *output, Stream *input)
        : SerialEscTelemetry(output, input) {}

    void processBytes(uint8_t *, uint16_t) override {}

    using SerialEscTelemetry::decoded;
    using SerialEscTelemetry::scheduleTelemetry;
};

struct Fixture
{
    Fixture()
        : serial(&stream, &stream)
    {
        crsfRouter.addConnector(&connector);
    }

    ~Fixture() { crsfRouter.removeConnector(&connector); }

    void schedule(uint8_t count)
    {
        for (uint8_t i = 0; i < count; ++i)
        {
            serial.scheduleTelemetry();
        }
    }

    MockStream stream;
    MockConnector connector;
    TestEscTelemetry serial;
};

constexpr uint8_t SCHEDULE_FRAMES = 10;
}

void test_missing_voltage_sends_rpm_without_battery()
{
    Fixture fixture;
    fixture.serial.decoded.currentDeciAmps = 500;
    fixture.serial.decoded.consumedMah = 0x1234;
    fixture.serial.decoded.rpm = 66990;
    fixture.serial.decoded.hasCurrent = true;
    fixture.serial.decoded.hasConsumedMah = true;
    fixture.serial.decoded.hasRpm = true;

    fixture.schedule(SCHEDULE_FRAMES);

    TEST_ASSERT_EQUAL_UINT32(SCHEDULE_FRAMES, fixture.connector.frames.size());
    TEST_ASSERT_FALSE(crsfBatterySensorDetected);
    const uint8_t expectedRpm[] = {0xC8, 0x06, 0x0C, 0x00, 0x01, 0x05, 0xAE, 0x7B};
    for (const auto &frame : fixture.connector.frames)
    {
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expectedRpm, frame.data(), sizeof(expectedRpm));
    }
}

void test_voltage_only_sends_battery_with_zero_current_and_capacity()
{
    Fixture fixture;
    fixture.serial.decoded.voltageDeciVolts = 500;
    fixture.serial.decoded.currentDeciAmps = 500;
    fixture.serial.decoded.consumedMah = 0x1234;
    fixture.serial.decoded.hasVoltage = true;

    for (uint8_t i = 0; i < SCHEDULE_FRAMES; ++i)
    {
        const size_t before = fixture.connector.frames.size();
        fixture.serial.scheduleTelemetry();
        TEST_ASSERT_EQUAL_UINT32((i & 1U) == 0 ? 1 : 0, fixture.connector.frames.size() - before);
    }

    TEST_ASSERT_EQUAL_UINT32(5, fixture.connector.frames.size());
    TEST_ASSERT_TRUE(crsfBatterySensorDetected);
    const uint8_t expectedBattery[] = {0xC8, 0x0A, 0x08, 0x01, 0xF4, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x54};
    for (const auto &frame : fixture.connector.frames)
    {
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expectedBattery, frame.data(), sizeof(expectedBattery));
    }
}

void test_missing_rpm_sends_battery_on_odd_frames_only()
{
    Fixture fixture;
    fixture.serial.decoded.voltageDeciVolts = 500;
    fixture.serial.decoded.currentDeciAmps = 500;
    fixture.serial.decoded.consumedMah = 0x1234;
    fixture.serial.decoded.hasVoltage = true;
    fixture.serial.decoded.hasCurrent = true;
    fixture.serial.decoded.hasConsumedMah = true;

    for (uint8_t i = 0; i < SCHEDULE_FRAMES; ++i)
    {
        const size_t before = fixture.connector.frames.size();
        fixture.serial.scheduleTelemetry();
        TEST_ASSERT_EQUAL_UINT32((i & 1U) == 0 ? 1 : 0, fixture.connector.frames.size() - before);
    }

    TEST_ASSERT_EQUAL_UINT32(5, fixture.connector.frames.size());
    const uint8_t expectedBattery[] = {0xC8, 0x0A, 0x08, 0x01, 0xF4, 0x01, 0xF4, 0x00, 0x12, 0x34, 0x00, 0x12};
    for (const auto &frame : fixture.connector.frames)
    {
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expectedBattery, frame.data(), sizeof(expectedBattery));
    }
}

void test_temperature_only_sends_temperature_on_every_slow_slot()
{
    Fixture fixture;
    fixture.serial.decoded.temperatureDeciCelsius = 750;
    fixture.serial.decoded.hasTemperature = true;

    fixture.schedule(SCHEDULE_FRAMES);

    TEST_ASSERT_EQUAL_UINT32(2, fixture.connector.frames.size());
    const uint8_t expectedTemperature[] = {0xC8, 0x05, 0x0D, 0x00, 0x02, 0xEE, 0xBB};
    for (const auto &frame : fixture.connector.frames)
    {
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expectedTemperature, frame.data(), sizeof(expectedTemperature));
    }
}

void test_bec_only_sends_bec_voltage_on_every_slow_slot()
{
    Fixture fixture;
    fixture.serial.decoded.becMillivolts = 8200;
    fixture.serial.decoded.hasBecVoltage = true;

    fixture.schedule(SCHEDULE_FRAMES);

    TEST_ASSERT_EQUAL_UINT32(2, fixture.connector.frames.size());
    const uint8_t expectedBecVoltage[] = {0xC8, 0x05, 0x0E, 0x81, 0x20, 0x08, 0xCB};
    for (const auto &frame : fixture.connector.frames)
    {
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expectedBecVoltage, frame.data(), sizeof(expectedBecVoltage));
    }
}

void test_no_flags_sends_nothing()
{
    Fixture fixture;
    fixture.serial.decoded.rpm = 66990;
    fixture.serial.decoded.voltageDeciVolts = 500;
    fixture.serial.decoded.currentDeciAmps = 500;
    fixture.serial.decoded.consumedMah = 0x1234;
    fixture.serial.decoded.temperatureDeciCelsius = 750;
    fixture.serial.decoded.becMillivolts = 8200;

    fixture.schedule(SCHEDULE_FRAMES);

    TEST_ASSERT_TRUE(fixture.connector.frames.empty());
    TEST_ASSERT_FALSE(crsfBatterySensorDetected);
}

void test_negative_temperature_encodes_signed()
{
    Fixture fixture;
    fixture.serial.decoded.temperatureDeciCelsius = -105;
    fixture.serial.decoded.hasTemperature = true;

    fixture.schedule(SCHEDULE_FRAMES);

    TEST_ASSERT_EQUAL_UINT32(2, fixture.connector.frames.size());
    const uint8_t expectedTemperature[] = {0xC8, 0x05, 0x0D, 0x00, 0xFF, 0x97, 0x42};
    for (const auto &frame : fixture.connector.frames)
    {
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expectedTemperature, frame.data(), sizeof(expectedTemperature));
    }
}

void test_all_flags_max_values_full_schedule()
{
    Fixture fixture;
    fixture.serial.decoded.rpm = 0xFFFFFF;
    fixture.serial.decoded.voltageDeciVolts = 0xFFFF;
    fixture.serial.decoded.currentDeciAmps = 0xFFFF;
    fixture.serial.decoded.consumedMah = 0xFFFF;
    fixture.serial.decoded.temperatureDeciCelsius = INT16_MAX;
    fixture.serial.decoded.becMillivolts = 0xFFFF;
    fixture.serial.decoded.hasRpm = true;
    fixture.serial.decoded.hasVoltage = true;
    fixture.serial.decoded.hasCurrent = true;
    fixture.serial.decoded.hasConsumedMah = true;
    fixture.serial.decoded.hasTemperature = true;
    fixture.serial.decoded.hasBecVoltage = true;

    fixture.schedule(SCHEDULE_FRAMES);

    TEST_ASSERT_EQUAL_UINT32(12, fixture.connector.frames.size());

    const uint8_t expectedBattery[] = {0xC8, 0x0A, 0x08, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0xFF, 0xFF, 0x00, 0x9B};
    const uint8_t expectedRpm[] = {0xC8, 0x06, 0x0C, 0x00, 0xFF, 0xFF, 0xFF, 0xFF};
    const uint8_t expectedTemperature[] = {0xC8, 0x05, 0x0D, 0x00, 0x7F, 0xFF, 0xF9};
    const uint8_t expectedBecVoltage[] = {0xC8, 0x05, 0x0E, 0x81, 0xFF, 0xFF, 0xD6};
    const uint8_t expectedFrameTypes[] = {
        CRSF_FRAMETYPE_BATTERY_SENSOR,
        CRSF_FRAMETYPE_RPM,
        CRSF_FRAMETYPE_BATTERY_SENSOR,
        CRSF_FRAMETYPE_RPM,
        CRSF_FRAMETYPE_BATTERY_SENSOR,
        CRSF_FRAMETYPE_TEMP,
        CRSF_FRAMETYPE_RPM,
        CRSF_FRAMETYPE_BATTERY_SENSOR,
        CRSF_FRAMETYPE_RPM,
        CRSF_FRAMETYPE_BATTERY_SENSOR,
        CRSF_FRAMETYPE_RPM,
        CRSF_FRAMETYPE_CELLS
    };

    for (uint8_t i = 0; i < sizeof(expectedFrameTypes); ++i)
    {
        TEST_ASSERT_EQUAL_HEX8(expectedFrameTypes[i], fixture.connector.frames[i][2]);
    }

    TEST_ASSERT_EQUAL_UINT8_ARRAY(expectedBattery, fixture.connector.frames[0].data(), sizeof(expectedBattery));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expectedRpm, fixture.connector.frames[1].data(), sizeof(expectedRpm));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expectedTemperature, fixture.connector.frames[5].data(), sizeof(expectedTemperature));
    TEST_ASSERT_EQUAL_UINT8_ARRAY(expectedBecVoltage, fixture.connector.frames[11].data(), sizeof(expectedBecVoltage));
}

void setUp()
{
    crsfBatterySensorDetected = false;
}

void tearDown()
{
}

int main(int argc, char **argv)
{
    UNITY_BEGIN();
    RUN_TEST(test_missing_voltage_sends_rpm_without_battery);
    RUN_TEST(test_voltage_only_sends_battery_with_zero_current_and_capacity);
    RUN_TEST(test_missing_rpm_sends_battery_on_odd_frames_only);
    RUN_TEST(test_temperature_only_sends_temperature_on_every_slow_slot);
    RUN_TEST(test_bec_only_sends_bec_voltage_on_every_slow_slot);
    RUN_TEST(test_no_flags_sends_nothing);
    RUN_TEST(test_negative_temperature_encodes_signed);
    RUN_TEST(test_all_flags_max_values_full_schedule);
    return UNITY_END();
}
