#include <cstdint>
#include <cstring>
#include <vector>

#include <unity.h>

#include "targets.h"
#include "common.h"
#include "config.h"
#include "crsf_protocol.h"
#include "device.h"
#include "devWIFI.h"
#include "OTA.h"
#include "rx-serial/SerialIO.h"
#include "rx-serial/SerialSBUS.h"
#include "rx-serial/SerialSUMD.h"

connectionState_e connectionState = disconnected;
bool connectionHasModelMatch = false;
bool teamraceHasModelMatch = true;
volatile bool wifiModeActive = false;
uint32_t ChannelData[CRSF_NUM_CHANNELS];
SerialIO *serialIO = nullptr;

void ChannelDataReset()
{
    for (unsigned i = 0; i < CRSF_NUM_CHANNELS; i++)
    {
        ChannelData[i] = CRSF_CHANNEL_VALUE_UNSET;
    }
}

void reconfigureSerial() {}

// devSerialIO only reads an output's mode
struct FakePwmChannel
{
    struct { uint8_t mode; } val;
    eServoOutputMode getMode() const { return (eServoOutputMode)val.mode; }
};

static struct
{
    eSerialProtocol protocol = PROTOCOL_SBUS;
    eFailsafeMode failsafeMode = FAILSAFE_NO_PULSES;
    uint8_t teamraceChannel = 4;
    uint8_t teamracePosition = 0;
    FakePwmChannel pwmChannel = {};

    eSerialProtocol GetSerialProtocol() const { return protocol; }
    eFailsafeMode GetFailsafeMode() const { return failsafeMode; }
    uint8_t GetTeamraceChannel() const { return teamraceChannel; }
    uint8_t GetTeamracePosition() const { return teamracePosition; }
    const FakePwmChannel *GetPwmChannel(uint8_t) const { return &pwmChannel; }
} fakeConfig;

// no PWM outputs, so no serial pins are taken from them (devSerialIO only watches them for changes)
#define GPIO_PIN_PWM_OUTPUTS_COUNT 0

#define config fakeConfig
#define TARGET_RX 1
#include "../../src/rx-serial/SerialIO.cpp"
#include "../../src/rx-serial/SerialSBUS.cpp"
#include "../../src/rx-serial/SerialSUMD.cpp"
#include "../../src/rx-serial/devSerialIO.cpp"
#undef TARGET_RX
#undef config

namespace
{
class MockSerialStream final : public Stream
{
public:
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override {}
    int availableForWrite() override { return 256; }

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

    std::vector<uint8_t> output;
};

constexpr uint32_t TEST_CHANNEL_BASE = 600;
constexpr uint32_t TEST_CHANNEL_STEP = 50;

void fillAllChannels()
{
    for (unsigned i = 0; i < CRSF_NUM_CHANNELS; i++)
    {
        ChannelData[i] = TEST_CHANNEL_BASE + i * TEST_CHANNEL_STEP;
    }
}

void setupConnectedDriver(SerialIO *driver, eSerialProtocol protocol)
{
    fakeConfig.protocol = protocol;
    fakeConfig.failsafeMode = FAILSAFE_NO_PULSES;
    fakeConfig.teamraceChannel = 4;
    fakeConfig.teamracePosition = 0;

    serialIO = driver;
    serialCtx[SERIAL0_CTX] = {};
    serialCtx[SERIAL0_CTX].io = &serialIO;
    Serial0_device.start();

    OtaUpdateSerializers(smHybridOr16ch, OTA4_PACKET_SIZE);
    OtaResetChannelDataComplete();
    fillAllChannels();
    TEST_ASSERT_TRUE(OtaIsChannelDataComplete(ChannelData));

    connectionState = connected;
    connectionHasModelMatch = true;
    teamraceHasModelMatch = true;
    wifiModeActive = false;

    Serial0_device.event();
}
}

static void test_sumd_suppresses_stale_frame_available_after_resync()
{
    MockSerialStream out;
    MockSerialStream in;
    SerialSUMD sumd(out, in);
    setupConnectedDriver(&sumd, PROTOCOL_SUMD);

    // First complete frame is sent normally.
    crsfRCFrameAvailable();
    TEST_ASSERT_EQUAL_INT(SUMD_CALLBACK_INTERVAL_MS, Serial0_device.timeout());
    TEST_ASSERT_EQUAL_UINT32(SUMD_FRAME_16CH_LEN, out.output.size());
    out.output.clear();

    // A good RC packet sets frameAvailable, then a re-sync resets ChannelData
    // and only a subset of channels arrives before timeout() runs.
    crsfRCFrameAvailable();
    ChannelDataReset();
    OtaResetChannelDataComplete();
    for (unsigned i = 0; i < 5; i++)
    {
        ChannelData[i] = TEST_CHANNEL_BASE + i * TEST_CHANNEL_STEP;
    }
    TEST_ASSERT_FALSE(OtaIsChannelDataComplete(ChannelData));

    TEST_ASSERT_EQUAL_INT(DURATION_IMMEDIATELY, Serial0_device.timeout());
    TEST_ASSERT_EQUAL_UINT32(0, out.output.size());

    // Once all required channels arrive, the next frame is sent with real data.
    fillAllChannels();
    TEST_ASSERT_TRUE(OtaIsChannelDataComplete(ChannelData));
    crsfRCFrameAvailable();
    TEST_ASSERT_EQUAL_INT(SUMD_CALLBACK_INTERVAL_MS, Serial0_device.timeout());
    TEST_ASSERT_EQUAL_UINT32(SUMD_FRAME_16CH_LEN, out.output.size());

    // Channel 6 (index 5) sits at bytes 13..14 in big-endian (us << 3).
    const uint16_t rawCh6 = (static_cast<uint16_t>(out.output[13]) << 8) | out.output[14];
    TEST_ASSERT_EQUAL_UINT16(CRSF_to_US(ChannelData[5]) << 3, rawCh6);
}

static void test_sbus_suppresses_stale_frame_available_after_resync()
{
    MockSerialStream out;
    MockSerialStream in;
    SerialSBUS sbus(out, in);
    setupConnectedDriver(&sbus, PROTOCOL_SBUS);

    crsfRCFrameAvailable();
    TEST_ASSERT_EQUAL_INT(SBUS_CALLBACK_INTERVAL_MS, Serial0_device.timeout());
    TEST_ASSERT_EQUAL_UINT32(25, out.output.size());
    out.output.clear();

    // Stale frameAvailable followed by TentativeConnection reset with no channels unpacked yet.
    crsfRCFrameAvailable();
    ChannelDataReset();
    OtaResetChannelDataComplete();
    TEST_ASSERT_FALSE(OtaIsChannelDataComplete(ChannelData));

    TEST_ASSERT_EQUAL_INT(DURATION_IMMEDIATELY, Serial0_device.timeout());
    TEST_ASSERT_EQUAL_UINT32(0, out.output.size());

    // After all channels are populated again, SBUS resumes emitting frames.
    fillAllChannels();
    TEST_ASSERT_TRUE(OtaIsChannelDataComplete(ChannelData));
    crsfRCFrameAvailable();
    TEST_ASSERT_EQUAL_INT(SBUS_CALLBACK_INTERVAL_MS, Serial0_device.timeout());
    TEST_ASSERT_EQUAL_UINT32(25, out.output.size());
    TEST_ASSERT_EQUAL_UINT8(0x0F, out.output[0]);
    TEST_ASSERT_EQUAL_UINT8(0x00, out.output[23]);
}

static void test_sbus_suppresses_stale_frame_missed_after_resync()
{
    MockSerialStream out;
    MockSerialStream in;
    SerialSBUS sbus(out, in);
    setupConnectedDriver(&sbus, PROTOCOL_SBUS);

    crsfRCFrameAvailable();
    TEST_ASSERT_EQUAL_INT(SBUS_CALLBACK_INTERVAL_MS, Serial0_device.timeout());
    TEST_ASSERT_EQUAL_UINT32(25, out.output.size());
    out.output.clear();

    // Stale frameMissed must not trigger an SBUS frame while ChannelData is incomplete.
    crsfRCFrameMissed();
    ChannelDataReset();
    OtaResetChannelDataComplete();
    TEST_ASSERT_FALSE(OtaIsChannelDataComplete(ChannelData));

    TEST_ASSERT_EQUAL_INT(DURATION_IMMEDIATELY, Serial0_device.timeout());
    TEST_ASSERT_EQUAL_UINT32(0, out.output.size());
}

static void test_sbus_failsafe_last_position_still_sends_when_disconnected()
{
    MockSerialStream out;
    MockSerialStream in;
    SerialSBUS sbus(out, in);
    setupConnectedDriver(&sbus, PROTOCOL_SBUS);
    fakeConfig.failsafeMode = FAILSAFE_LAST_POSITION;

    crsfRCFrameAvailable();
    TEST_ASSERT_EQUAL_INT(SBUS_CALLBACK_INTERVAL_MS, Serial0_device.timeout());
    out.output.clear();

    // LostConnection() transitions to disconnected and resets completeness
    // while keeping the last ChannelData values to hold.
    connectionState = disconnected;
    OtaResetChannelDataComplete();
    Serial0_device.event();

    TEST_ASSERT_EQUAL_INT(SBUS_CALLBACK_INTERVAL_MS, Serial0_device.timeout());
    TEST_ASSERT_EQUAL_UINT32(25, out.output.size());
    TEST_ASSERT_BITS_HIGH(SBUS_FLAG_FAILSAFE_ACTIVE, out.output[23]);
}

static void test_teamrace_state_unchanged_during_incomplete_resync()
{
    MockSerialStream out;
    MockSerialStream in;
    SerialSBUS sbus(out, in);
    setupConnectedDriver(&sbus, PROTOCOL_SBUS);

    fakeConfig.teamraceChannel = 4;
    fakeConfig.teamracePosition = 4; // "Mid" -> SWITCH3b == 7
    ChannelData[4] = CRSF_CHANNEL_VALUE_MID;

    crsfRCFrameAvailable();
    TEST_ASSERT_EQUAL_INT(SBUS_CALLBACK_INTERVAL_MS, Serial0_device.timeout());
    TEST_ASSERT_EQUAL_INT(troiPass, serialCtx[SERIAL0_CTX].teamraceOutputInhibitState);
    TEST_ASSERT_TRUE(teamraceHasModelMatch);
    out.output.clear();

    // Stale frameAvailable followed by reset must not feed UNSET into teamrace evaluation.
    crsfRCFrameAvailable();
    ChannelDataReset();
    OtaResetChannelDataComplete();

    TEST_ASSERT_EQUAL_INT(DURATION_IMMEDIATELY, Serial0_device.timeout());
    TEST_ASSERT_EQUAL_UINT32(0, out.output.size());
    TEST_ASSERT_EQUAL_INT(troiPass, serialCtx[SERIAL0_CTX].teamraceOutputInhibitState);
    TEST_ASSERT_TRUE(teamraceHasModelMatch);
}

// Checks a frame of each driver. Channel 1 is enough, the scenarios only move that one
static void assertFrame(const SerialSUMD &, const std::vector<uint8_t> &frame, bool failsafed, uint32_t ch1)
{
    TEST_ASSERT_EQUAL_UINT32(SUMD_FRAME_16CH_LEN, frame.size());
    TEST_ASSERT_EQUAL_HEX8(0x01, frame[1]); // not flagged while holding the last position
    TEST_ASSERT_EQUAL_UINT16(CRSF_to_US(ch1) << 3, frame[3] << 8 | frame[4]);
}

static void assertFrame(const SerialSBUS &, const std::vector<uint8_t> &frame, bool failsafed, uint32_t ch1)
{
    TEST_ASSERT_EQUAL_UINT32(25, frame.size());
    TEST_ASSERT_EQUAL_HEX8(failsafed ? SBUS_FLAG_FAILSAFE_ACTIVE : 0, frame[23]);
    TEST_ASSERT_EQUAL_UINT16(ch1, frame[1] | (frame[2] & 0x07) << 8);
}

template <typename Driver>
struct FailsafeTest
{
    MockSerialStream out;
    MockSerialStream in;
    Driver driver {out, in};

    explicit FailsafeTest(eFailsafeMode mode)
    {
        setupConnectedDriver(&driver, PROTOCOL_SBUS); // the protocol only matters when it changes
        fakeConfig.failsafeMode = mode;
    }

    void send()
    {
        out.output.clear();
        if (connectionState == connected)
        {
            crsfRCFrameAvailable();
        }
        Serial0_device.timeout();
    }

    void expectSent(bool failsafed, uint32_t ch1)
    {
        send();
        assertFrame(driver, out.output, failsafed, ch1);
    }

    void expectNothingSent()
    {
        send();
        TEST_ASSERT_EQUAL_UINT32(0, out.output.size());
    }
};

template <typename Driver>
static void test_last_position_is_held()
{
    FailsafeTest<Driver> test(FAILSAFE_LAST_POSITION);
    fakeConfig.teamracePosition = 4; // "Mid"
    ChannelData[4] = CRSF_CHANNEL_VALUE_MID;
    test.expectSent(false, TEST_CHANNEL_BASE);

    // Another model is selected on the TX and its sticks move
    connectionHasModelMatch = false;
    ChannelData[0] = CRSF_CHANNEL_VALUE_2000;
    test.expectSent(true, TEST_CHANNEL_BASE);
    connectionHasModelMatch = true;
    test.expectSent(false, CRSF_CHANNEL_VALUE_2000);

    // Another teamrace position, which is confirmed by the second frame
    ChannelData[4] = CRSF_CHANNEL_VALUE_1000;
    ChannelData[0] = CRSF_CHANNEL_VALUE_1000;
    for (unsigned i = 0; i < 3; i++)
    {
        test.expectSent(true, CRSF_CHANNEL_VALUE_2000);
    }

    // TentativeConnection() has reset ChannelData, but the lock timed out
    connectionState = disconnected;
    ChannelDataReset();
    OtaResetChannelDataComplete();
    Serial0_device.event();
    test.expectSent(true, CRSF_CHANNEL_VALUE_2000);
}

template <typename Driver>
static void test_nothing_is_sent_without_a_position_to_hold()
{
    FailsafeTest<Driver> test(FAILSAFE_LAST_POSITION);
    connectionHasModelMatch = false;
    test.expectNothingSent();
}

template <typename Driver>
static void test_no_pulses_sends_nothing()
{
    FailsafeTest<Driver> test(FAILSAFE_NO_PULSES);
    test.expectSent(false, TEST_CHANNEL_BASE);
    connectionHasModelMatch = false;
    test.expectNothingSent();
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_sumd_suppresses_stale_frame_available_after_resync);
    RUN_TEST(test_sbus_suppresses_stale_frame_available_after_resync);
    RUN_TEST(test_sbus_suppresses_stale_frame_missed_after_resync);
    RUN_TEST(test_sbus_failsafe_last_position_still_sends_when_disconnected);
    RUN_TEST(test_teamrace_state_unchanged_during_incomplete_resync);
    RUN_TEST(test_last_position_is_held<SerialSUMD>);
    RUN_TEST(test_nothing_is_sent_without_a_position_to_hold<SerialSUMD>);
    RUN_TEST(test_no_pulses_sends_nothing<SerialSUMD>);
    RUN_TEST(test_last_position_is_held<SerialSBUS>);
    RUN_TEST(test_nothing_is_sent_without_a_position_to_hold<SerialSBUS>);
    RUN_TEST(test_no_pulses_sends_nothing<SerialSBUS>);
    return UNITY_END();
}
