#include <cstdint>
#include <vector>

#include <unity.h>

// Include every header devAnalogVbat.cpp uses before TARGET_RX is defined below:
// the shared headers must be parsed as in every other native test, and #pragma once
// then makes the .cpp's own includes no-ops. (hardware.h has no include guard and
// already comes in via common.h, so it is not included again here.)
#include "Arduino.h"
#include "common.h"
#include "config.h"
#include "CRSFRouter.h"
#include "device.h"
#include "logging.h"
// AnalogVbat is in lib_ignore for native (VbatCalibration.cpp needs the Arduino
// core), so its files are reached by relative path rather than the library include path
#include "../../lib/AnalogVbat/devAnalogVbat.h"
#include "../../lib/AnalogVbat/median.h"

// ---- Stubs for what devAnalogVbat.cpp needs from the rest of the firmware ----

connectionState_e connectionState = connected;
bool crsfBatterySensorDetected = false;
bool srxl2BatterySensorDetected = false;
CRSFRouter crsfRouter;

// Fake hardware layout for the single vbat source
static struct
{
    int pin = 1;
    int offset = 0;
    int scale = 1000;
    int noReading = -1;
} layout;

int hardware_pin(nameType name)
{
    return name == HARDWARE_vbat ? layout.pin : UNDEF_PIN;
}

int hardware_int(nameType name)
{
    switch (name)
    {
    case HARDWARE_vbat_offset: return layout.offset;
    case HARDWARE_vbat_scale: return layout.scale;
    case HARDWARE_vbat_noreading: return layout.noReading;
    default: return -1;
    }
}

// Raw ADC value returned by analogRead(); either a constant or a repeating pattern
static std::vector<uint32_t> adcPattern;
static size_t adcPatternPos;
static int analogRead(int pin)
{
    (void)pin;
    uint32_t value = adcPattern[adcPatternPos];
    adcPatternPos = (adcPatternPos + 1) % adcPattern.size();
    return value;
}

// Only GetSerialProtocol() is used, so stand in for the RX config object
static struct
{
    eSerialProtocol protocol = PROTOCOL_CRSF;
    eSerialProtocol GetSerialProtocol() const { return protocol; }
} fakeConfig;
#define config fakeConfig

// devAnalogVbat is receiver-only code; enable it just for the module itself
#define TARGET_RX 1
#include "../../lib/AnalogVbat/devAnalogVbat.cpp"
#undef TARGET_RX

#undef config

// ---- Test helpers ----

class MockConnector : public CRSFConnector
{
public:
    MockConnector() { addDevice(CRSF_ADDRESS_RADIO_TRANSMITTER); }

    void forwardMessage(const crsf_header_t *message) override
    {
        const uint8_t *bytes = reinterpret_cast<const uint8_t *>(message);
        frames.emplace_back(bytes, bytes + message->frame_size + CRSF_FRAME_NOT_COUNTED_BYTES);
    }

    std::vector<std::vector<uint8_t>> frames;
};

static MockConnector connector;

static void setAdc(uint32_t value)
{
    adcPattern = {value};
    adcPatternPos = 0;
}

// Advance the clock one sample interval and run the device's timeout
static void sample(unsigned count = 1)
{
    while (count--)
    {
        nativeClockMs() += VBAT_SAMPLE_INTERVAL;
        AnalogVbat_device.timeout();
    }
}

static std::vector<std::vector<uint8_t>> framesOfType(uint8_t type)
{
    std::vector<std::vector<uint8_t>> result;
    for (const auto &frame : connector.frames)
        if (frame[2] == type)
            result.push_back(frame);
    return result;
}

static uint16_t be16(const std::vector<uint8_t> &frame, size_t pos)
{
    return (frame[pos] << 8) | frame[pos + 1];
}

// Battery frame (0x08): voltage in 100mV units, first field of the payload
static uint16_t batteryVoltage(const std::vector<uint8_t> &frame) { return be16(frame, 3); }
// Cells frame (0x0E): source_id byte, then the first cell in mV
static uint16_t firstCellMilliVolts(const std::vector<uint8_t> &frame) { return be16(frame, 4); }

void setUp()
{
    // Reset the module's state so every test starts from a fresh boot
    for (uint8_t i = 0; i < VOLTAGE_SOURCE_COUNT; ++i)
    {
        voltageSmooth[i].clear();
        voltageSourceConnected[i] = false;
        voltageSourceDebounce[i] = 0;
        voltageSourceSamples[i] = 0;
        lastSourceMilliVolts[i] = 0;
    }
    calibrationActive = false;
    nativeClockMs() = 100000;
    lastTelemSentMs = nativeClockMs();

    layout = {};
    setAdc(0);
    connectionState = connected;
    crsfBatterySensorDetected = false;
    srxl2BatterySensorDetected = false;
    fakeConfig.protocol = PROTOCOL_CRSF;

    connector.frames.clear();
    AnalogVbat_device.start();
}

// ---- Tests ----

void test_reports_scaled_voltage()
{
    // (1000 - 0) * 10000 / 1000 = 10000mV
    setAdc(1000);
    sample(VBAT_SMOOTH_CNT);

    auto battery = framesOfType(CRSF_FRAMETYPE_BATTERY_SENSOR);
    auto cells = framesOfType(CRSF_FRAMETYPE_CELLS);
    TEST_ASSERT_EQUAL(1, battery.size());
    TEST_ASSERT_EQUAL(1, cells.size());
    TEST_ASSERT_EQUAL(100, batteryVoltage(battery[0]));
    TEST_ASSERT_EQUAL(10000, firstCellMilliVolts(cells[0]));
}

void test_reading_below_positive_offset_is_zero_not_65V()
{
    // Nothing connected on a target with a positive offset and no noreading
    // threshold (e.g. a 3.x layout upgraded to 4.x). Used to wrap to ~65V.
    layout.offset = 12;
    layout.scale = 400;
    setAdc(0);
    // The first report only happens on a change, so let the 5s fallback send it
    sample(VBAT_MIN_CRSFRATE / VBAT_SAMPLE_INTERVAL);

    auto battery = framesOfType(CRSF_FRAMETYPE_BATTERY_SENSOR);
    auto cells = framesOfType(CRSF_FRAMETYPE_CELLS);
    TEST_ASSERT_EQUAL(1, battery.size());
    TEST_ASSERT_EQUAL(0, batteryVoltage(battery[0]));
    TEST_ASSERT_EQUAL(0, firstCellMilliVolts(cells[0]));
}

void test_unchanged_voltage_resent_every_5s()
{
    setAdc(1000);
    sample(VBAT_SMOOTH_CNT);
    TEST_ASSERT_EQUAL(1, framesOfType(CRSF_FRAMETYPE_CELLS).size());

    // Same reading: nothing more until 5s have passed
    sample(VBAT_MIN_CRSFRATE / VBAT_SAMPLE_INTERVAL - 1);
    TEST_ASSERT_EQUAL(1, framesOfType(CRSF_FRAMETYPE_CELLS).size());
    sample();
    TEST_ASSERT_EQUAL(2, framesOfType(CRSF_FRAMETYPE_CELLS).size());
}

void test_5s_fallback_sent_when_source_not_connected()
{
    // Below the noreading threshold: the source never connects, but the
    // minimum rate must still send 0V
    layout.noReading = 13;
    setAdc(13);
    sample(VBAT_MIN_CRSFRATE / VBAT_SAMPLE_INTERVAL - 1);
    TEST_ASSERT_EQUAL(0, connector.frames.size());

    sample();
    auto cells = framesOfType(CRSF_FRAMETYPE_CELLS);
    TEST_ASSERT_EQUAL(1, cells.size());
    TEST_ASSERT_EQUAL(0, firstCellMilliVolts(cells[0]));

    sample(VBAT_MIN_CRSFRATE / VBAT_SAMPLE_INTERVAL);
    TEST_ASSERT_EQUAL(2, framesOfType(CRSF_FRAMETYPE_CELLS).size());
}

void test_noise_around_threshold_does_not_connect()
{
    // A floating input at the threshold with frequent single-sample spikes above it
    layout.noReading = 13;
    adcPattern = {13, 14, 13, 13, 15, 13, 14, 14, 13};
    adcPatternPos = 0;

    sample(3 * VBAT_MIN_CRSFRATE / VBAT_SAMPLE_INTERVAL);

    TEST_ASSERT_FALSE(voltageSourceConnected[0]);
    for (const auto &frame : framesOfType(CRSF_FRAMETYPE_CELLS))
        TEST_ASSERT_EQUAL(0, firstCellMilliVolts(frame));
    // Only the 5s fallback frames
    TEST_ASSERT_EQUAL(3, framesOfType(CRSF_FRAMETYPE_CELLS).size());
}

void test_connect_debounce_then_disconnect_reports_zero()
{
    layout.noReading = 13;
    setAdc(1000);

    // Debounce period, then a full filter of fresh samples, before the first report
    sample(VBAT_CONNECT_DEBOUNCE - 1);
    TEST_ASSERT_FALSE(voltageSourceConnected[0]);
    sample();
    TEST_ASSERT_TRUE(voltageSourceConnected[0]);
    // The sample that completes the debounce is the first one in the filter
    sample(VBAT_SMOOTH_CNT - 1);
    auto cells = framesOfType(CRSF_FRAMETYPE_CELLS);
    TEST_ASSERT_EQUAL(1, cells.size());
    TEST_ASSERT_EQUAL(10000, firstCellMilliVolts(cells[0]));

    // Battery unplugged: 0V is sent as soon as the debounce completes
    setAdc(0);
    sample(VBAT_CONNECT_DEBOUNCE);
    TEST_ASSERT_FALSE(voltageSourceConnected[0]);
    cells = framesOfType(CRSF_FRAMETYPE_CELLS);
    TEST_ASSERT_EQUAL(2, cells.size());
    TEST_ASSERT_EQUAL(0, firstCellMilliVolts(cells[1]));
}

void test_reconnect_does_not_mix_old_samples()
{
    layout.noReading = 13;
    setAdc(2000);
    sample(VBAT_CONNECT_DEBOUNCE + VBAT_SMOOTH_CNT);
    setAdc(0);
    sample(VBAT_CONNECT_DEBOUNCE);
    connector.frames.clear();

    // Reconnect at a different voltage: the first report must be the new value only
    setAdc(1000);
    sample(VBAT_CONNECT_DEBOUNCE + VBAT_SMOOTH_CNT - 1);
    auto cells = framesOfType(CRSF_FRAMETYPE_CELLS);
    TEST_ASSERT_EQUAL(1, cells.size());
    TEST_ASSERT_EQUAL(10000, firstCellMilliVolts(cells[0]));
}

void test_nothing_sent_while_link_down()
{
    connectionState = disconnected;
    setAdc(1000);
    sample(2 * VBAT_MIN_CRSFRATE / VBAT_SAMPLE_INTERVAL);
    TEST_ASSERT_EQUAL(0, connector.frames.size());
}

void test_battery_frame_skipped_when_external_sensor_present()
{
    crsfBatterySensorDetected = true;
    setAdc(1000);
    sample(VBAT_SMOOTH_CNT);
    TEST_ASSERT_EQUAL(0, framesOfType(CRSF_FRAMETYPE_BATTERY_SENSOR).size());
    TEST_ASSERT_EQUAL(1, framesOfType(CRSF_FRAMETYPE_CELLS).size());
}

void test_receiver_voltage_remains_available_with_other_battery_sources()
{
    const struct
    {
        bool external;
        bool smart;
        eSerialProtocol protocol;
        unsigned batteryFrames;
    } cases[] = {
        {false, false, PROTOCOL_CRSF, 1},
        {true, false, PROTOCOL_CRSF, 0},
        {false, true, PROTOCOL_CRSF, 0},
        {true, true, PROTOCOL_CRSF, 0},
        {false, false, PROTOCOL_MAVLINK, 0},
        {false, false, PROTOCOL_CRSF, 1},
    };
    setAdc(1000);
    for (const auto &test : cases)
    {
        crsfBatterySensorDetected = test.external;
        srxl2BatterySensorDetected = test.smart;
        fakeConfig.protocol = test.protocol;
        connector.frames.clear();
        sample(VBAT_MIN_CRSFRATE / VBAT_SAMPLE_INTERVAL);
        TEST_ASSERT_EQUAL(test.batteryFrames, framesOfType(CRSF_FRAMETYPE_BATTERY_SENSOR).size());
        TEST_ASSERT_EQUAL(1, framesOfType(CRSF_FRAMETYPE_CELLS).size());
    }
}

int main(int argc, char **argv)
{
    crsfRouter.addConnector(&connector);

    UNITY_BEGIN();
    RUN_TEST(test_reports_scaled_voltage);
    RUN_TEST(test_reading_below_positive_offset_is_zero_not_65V);
    RUN_TEST(test_unchanged_voltage_resent_every_5s);
    RUN_TEST(test_5s_fallback_sent_when_source_not_connected);
    RUN_TEST(test_noise_around_threshold_does_not_connect);
    RUN_TEST(test_connect_debounce_then_disconnect_reports_zero);
    RUN_TEST(test_reconnect_does_not_mix_old_samples);
    RUN_TEST(test_nothing_sent_while_link_down);
    RUN_TEST(test_battery_frame_skipped_when_external_sensor_present);
    RUN_TEST(test_receiver_voltage_remains_available_with_other_battery_sources);
    UNITY_END();

    return 0;
}

void tearDown() {}
