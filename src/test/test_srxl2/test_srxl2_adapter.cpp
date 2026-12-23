#include <unity.h>
#include <cstring>
#include <string>
#include <vector>
#include "SX12xxDriverCommon.h" // Load the native hardware boundary first.
#define PLATFORM_ESP32 // Include the real secondary enum without ESP-IDF hardware.
#include "common.h"
#undef PLATFORM_ESP32
#include "CRSFRouter.h"
#include "RXOTAConnector.h"
#include "binary_serial.h"
using std::min;

connectionState_e connectionState = connected;
bool connectionHasModelMatch = true, teamraceHasModelMatch = true;
bool crsfBatterySensorDetected = false;
bool srxl2BatterySensorDetected = false;
uint32_t ChannelData[CRSF_NUM_CHANNELS] = {};
CRSFRouter crsfRouter;
static bool uartReceiving = false;
static bool secondaryReceiving = false;
static struct {
    eSerialProtocol primary = PROTOCOL_SRXL2;
    eSerial1Protocol secondary = PROTOCOL_SERIAL1_OFF;
    eSerialProtocol GetSerialProtocol() const { return primary; }
    eSerial1Protocol GetSerial1Protocol() const { return secondary; }
} config;
static struct { bool is_airport = false; } firmwareOptions;
static uint32_t nowUs;
static unsigned long testMicros() { return nowUs; }
static bool busDriving, txDrained, releasedBeforeDrain;
static uint32_t txBaud = 115200;
static bool unsafeBaudChange;
static unsigned transportResets[2] = {};
static void resetTxHardware(uint8_t port, uint32_t rate)
{
    ++transportResets[port];
    txDrained = true;
    txBaud = rate;
}
static void changeTxBaud(uint32_t rate)
{
    unsafeBaudChange |= busDriving || !txDrained;
    txBaud = rate;
}
static bool autoTxDone = true;
static uint32_t txInterruptDelayUs;
static bool replyBlocked;
static UartStartupSpy uartStartup;
static UartStartupSpy uartStartup1;
static constexpr uint32_t SERIAL_8N1 = 0x800001c;
static void (*txDoneInterrupt)(void *);
static void *txDoneArgument;
static bool irqAllocationSucceeds = true;
static bool installTxInterrupt(void (*handler)(void *), void *argument)
{
    if (!irqAllocationSucceeds) return false;
    txDoneInterrupt = handler;
    txDoneArgument = argument;
    return true;
}
static std::string *immediateReplyInput;
static std::string immediateReply;
static std::string *startupInput;
static std::string startupAnnouncement, startupReply;
static uint32_t startupInjectUs;
static uint32_t startupSecondInjectUs;
static uint32_t startupRxBusyUntilUs;
static std::string startupSecondAnnouncement;
static void startupYield()
{
    nowUs += 1000;
    if (startupRxBusyUntilUs && nowUs == startupRxBusyUntilUs) uartReceiving = false;
    if (startupInput && nowUs == startupInjectUs) startupInput->append(startupAnnouncement);
    if (startupInput && nowUs == startupSecondInjectUs) startupInput->append(startupSecondAnnouncement);
}
static void startBusTransmit() { busDriving = true; txDrained = false; }
static void drainBusTransmit()
{
    if (!busDriving) return;
    txDrained = true;
    nowUs += txInterruptDelayUs;
    if (txDoneInterrupt) txDoneInterrupt(txDoneArgument);
    if (immediateReplyInput)
    {
        replyBlocked |= busDriving;
        if (!busDriving) immediateReplyInput->append(immediateReply);
    }
}
static void releaseBusTransmit()
{
    releasedBeforeDrain |= !txDrained;
    busDriving = false;
}

// Substitute only the clock and GPIO boundary; execute the actual adapter/router.
#define SRXL2_ADAPTER_TEST
#define SRXL2_EARLY_STARTUP_PIN 3
#define SRXL2_EARLY_BEGIN_TX() startBusTransmit()
#define SRXL2_EARLY_RELEASE_TX() releaseBusTransmit()
#define SRXL2_EARLY_YIELD() startupYield()
#define SRXL2_HARDWARE_RX_BUSY() (port == 0 ? uartReceiving : secondaryReceiving)
#define SRXL2_INSTALL_TX_IRQ(handler, argument) installTxInterrupt(handler, argument)
#define SRXL2_REMOVE_TX_IRQ() (txDoneInterrupt = nullptr)
#define SRXL2_BEGIN_TX() startBusTransmit()
#define SRXL2_POLL_TX_IRQ() do { if (autoTxDone) drainBusTransmit(); } while (0)
#define SRXL2_RELEASE_TX() releaseBusTransmit()
#define SRXL2_SET_TX_BAUD(rate) changeTxBaud(rate)
#define SRXL2_RESET_TX(rate) resetTxHardware(port, rate)
#define micros testMicros
#define Serial uartStartup
#define Serial1 uartStartup1
#include "../../src/rx-serial/SerialSRXL2.cpp"
#undef Serial
#undef Serial1
#undef micros
#undef SRXL2_HARDWARE_RX_BUSY
#undef SRXL2_BEGIN_TX
#undef SRXL2_POLL_TX_IRQ
#undef SRXL2_RELEASE_TX
#include "../../src/rx-serial/SerialIO.cpp"

class Capture : public RXOTAConnector
{
public:
    std::vector<std::vector<uint8_t>> frames;
    void forwardMessage(const crsf_header_t *message) override
    {
        RXOTAConnector::forwardMessage(message);
        auto p = reinterpret_cast<const uint8_t *>(message);
        frames.emplace_back(p, p + message->frame_size + 2);
    }
} capture;

void setUp()
{
    srxl2Owner = nullptr; // Unity aborts a failing assertion without C++ stack unwinding.
    startupState = SRXL2StartupState();
    nowUs = 0;
    connectionState = connected;
    connectionHasModelMatch = teamraceHasModelMatch = true;
    crsfBatterySensorDetected = srxl2BatterySensorDetected = false;
    capture.frames.clear();
    uint8_t queuedSize, queued[CRSF_MAX_PACKET_LEN];
    while (capture.GetNextPayload(&queuedSize, queued)) {}
    uartReceiving = false;
    secondaryReceiving = false;
    config.primary = PROTOCOL_SRXL2;
    config.secondary = PROTOCOL_SERIAL1_OFF;
    firmwareOptions.is_airport = false;
    irqAllocationSucceeds = true;
    busDriving = txDrained = releasedBeforeDrain = false;
    txBaud = 115200;
    unsafeBaudChange = false;
    transportResets[0] = transportResets[1] = 0;
    autoTxDone = true;
    txInterruptDelayUs = 0;
    replyBlocked = false;
    uartStartup = UartStartupSpy();
    uartStartup1 = UartStartupSpy();
    txDoneInterrupt = nullptr;
    immediateReplyInput = nullptr;
    immediateReply.clear();
    startupInput = nullptr;
    startupAnnouncement.clear();
    startupReply.clear();
    startupInjectUs = 0;
    startupSecondInjectUs = 0;
    startupRxBusyUntilUs = 0;
    startupSecondAnnouncement.clear();
    for (auto &channel : ChannelData) channel = CRSF_CHANNEL_VALUE_UNSET;
    capture.addDevice(CRSF_ADDRESS_RADIO_TRANSMITTER);
    crsfRouter.addConnector(&capture);
}
void tearDown() { crsfRouter.removeConnector(&capture); }

static const uint8_t hello[] = {0xA6,0x21,14,0x40,0x21,10,0,0,0x11,0x22,0x33,0x44,0xC9,0xE7};
static const uint8_t esc[] = {0xA6,0x80,22,0x21,0x20,0,0x30,0x39,4,0xD2,1,0x5E,3,0xE8,0,0xFA,15,0x78,0x64,0x64,0x74,0x74};
static const uint8_t battery[] = {0xA6,0x80,22,0x21,0x42,0,0,0xF6,0xB8,0x0B,0,0,0x39,0x30,1,0x0E,0xD0,0x0E,0,0,0x97,0x9C};
static const uint8_t cells[] = {0xA6,0x80,22,0x21,0x42,0,0x10,0x19,1,0x10,2,0x10,3,0x10,0xFF,0xFF,0,0,0xFF,0xFF,0x28,0xD3};
static const uint8_t identity[] = {0xA6,0x80,22,0x21,0x42,0,0x80,1,3,1,1,0,0x11,0x22,0x33,0x44,0x55,0x66,0x77,0x88,0x4D,0x81};

class StartupTxStream : public BinaryStringStream
{
public:
    using BinaryStringStream::BinaryStringStream;
    uint32_t startedUs = 0;
    size_t write(const uint8_t *bytes, size_t size) override
    {
        startedUs = nowUs;
        return BinaryStringStream::write(bytes, size);
    }
    void flush() override
    {
        nowUs += 1216;
        txDrained = true;
        if (startupInput) startupInput->append(startupReply);
    }
};

void test_early_startup_ack_handles_a_fresh_announcement_and_releases_the_wire()
{
    const uint8_t announcement[] = {0xA6,0x21,14,0x40,0,10,0,0,0,0,0,1,0x38,0x4E};
    for (uint32_t start : {50000u, 0xFFFFF000u, uint32_t(0u - 11000u)})
    {
        nowUs = start;
        busDriving = txDrained = releasedBeforeDrain = false;
        std::string in, out;
        BinaryStringStream rx(in);
        StartupTxStream tx(out);
        startupInput = &in;
        startupInjectUs = start + 10000;
        startupAnnouncement.assign(reinterpret_cast<const char *>(announcement), sizeof(announcement));
        startupReply.assign(reinterpret_cast<const char *>(hello), sizeof(hello));
        SRXL2StartupState state;
        listenForEarlyESC(rx, tx, 0x12345678, state);
        TEST_ASSERT_EQUAL_UINT32(start + 11000, tx.startedUs); // Two-character idle before ACK.
        TEST_ASSERT_EQUAL_UINT32(start + 12216, state.ackEndUs);
        TEST_ASSERT_EQUAL_UINT32(start + 32216, nowUs);
        TEST_ASSERT_EQUAL(14, out.size()); // ACK only; no final broadcast or control packets.
        TEST_ASSERT_EQUAL_HEX8(0x40, uint8_t(out[4]));
        TEST_ASSERT_EQUAL_HEX8(0, uint8_t(out[6]));
        TEST_ASSERT_EQUAL_HEX8(3, uint8_t(out[7]));
        TEST_ASSERT_EQUAL(0, rx.available()); // Both the announcement and addressed reply were consumed.
        TEST_ASSERT_FALSE(busDriving);
        TEST_ASSERT_FALSE(releasedBeforeDrain);
    }
}

void test_early_startup_does_not_ack_corrupt_or_nonannouncement_frames()
{
    const uint8_t announcement[] = {0xA6,0x21,14,0x40,0,10,0,0,0,0,0,1,0x38,0x4E};
    nowUs = 50000;
    std::string in(reinterpret_cast<const char *>(announcement), sizeof(announcement)), out;
    in.back() ^= 1; // Buffered corruption must not trigger an ACK either.
    BinaryStringStream rx(in);
    StartupTxStream tx(out);
    startupInput = &in;
    startupInjectUs = 60000;
    startupAnnouncement.assign(reinterpret_cast<const char *>(announcement), sizeof(announcement));
    startupAnnouncement.back() ^= 1; // Corrupt CRC, then a valid addressed reply, then a partial announcement.
    startupAnnouncement.append(reinterpret_cast<const char *>(hello), sizeof(hello));
    startupAnnouncement.append(reinterpret_cast<const char *>(announcement), 7);
    SRXL2StartupState state;
    listenForEarlyESC(rx, tx, 0x12345678, state);
    TEST_ASSERT_TRUE(out.empty());
    TEST_ASSERT_EQUAL(0, state.ackEndUs);
    TEST_ASSERT_EQUAL_UINT32(300000, nowUs);
    TEST_ASSERT_FALSE(busDriving);
}

void test_early_startup_acknowledges_buffered_announcements_after_hardware_idle()
{
    const uint8_t announcement[] = {0xA6,0x21,14,0x40,0,10,0,0,0,0,0,1,0x38,0x4E};
    nowUs = 50000;
    std::string in, out;
    for (unsigned i = 0; i < 9; ++i) in.append(reinterpret_cast<const char *>(announcement), sizeof(announcement));
    BinaryStringStream rx(in);
    StartupTxStream tx(out);
    startupInput = &in;
    startupReply.assign(reinterpret_cast<const char *>(hello), sizeof(hello));
    uartReceiving = true;
    startupRxBusyUntilUs = 53000;
    SRXL2StartupState state;
    listenForEarlyESC(rx, tx, 0x12345678, state);
    TEST_ASSERT_EQUAL(14, out.size());
    TEST_ASSERT_EQUAL_UINT32(54000, tx.startedUs);
    TEST_ASSERT_EQUAL_UINT32(55216, state.ackEndUs);
    TEST_ASSERT_EQUAL(0, rx.available()); // Queued announcements and the fresh addressed reply were consumed.
    TEST_ASSERT_FALSE(busDriving);
    TEST_ASSERT_FALSE(releasedBeforeDrain);
}

void test_early_startup_recovers_after_unsuitable_input_before_an_announcement()
{
    const uint8_t announcement[] = {0xA6,0x21,14,0x40,0,10,0,0,0,0,0,1,0x38,0x4E};
    for (const std::string prefix : {std::string("\xA6\x21\x50", 3), std::string(reinterpret_cast<const char *>(hello), sizeof(hello))})
    {
        nowUs = 50000;
        std::string in, out;
        BinaryStringStream rx(in);
        StartupTxStream tx(out);
        startupInput = &in;
        startupInjectUs = 60000;
        startupAnnouncement = prefix;
        startupSecondInjectUs = 100000;
        startupSecondAnnouncement.assign(reinterpret_cast<const char *>(announcement), sizeof(announcement));
        startupReply.clear();
        SRXL2StartupState state;
        listenForEarlyESC(rx, tx, 0x12345678, state);
        TEST_ASSERT_EQUAL_UINT32(101000, tx.startedUs);
        TEST_ASSERT_EQUAL(14, out.size());
        TEST_ASSERT_EQUAL_HEX8(0x40, uint8_t(out[4]));
        TEST_ASSERT_FALSE(busDriving);
    }
}

static void send(SerialSRXL2 &driver, uint32_t time);
static void assert_neutral(const std::string &out, uint8_t command);
static void deliver(SerialSRXL2 &driver, bool available, uint32_t *channels);
void test_normal_driver_finishes_acknowledged_startup_without_an_addressed_reply()
{
    const uint8_t announcement[] = {0xA6,0x21,14,0x40,0,10,0,0,0,0,0,1,0x38,0x4E};
    nowUs = 50000;
    std::string bootIn(reinterpret_cast<const char *>(announcement), sizeof(announcement)), bootOut;
    BinaryStringStream bootRx(bootIn);
    StartupTxStream bootTx(bootOut);
    startupInput = &bootIn;
    startupReply.clear(); // Spec/reference permits no duplicate addressed reply after an announcement.
    listenForEarlyESC(bootRx, bootTx, 0x12345678, startupState);
    TEST_ASSERT_EQUAL(14, bootOut.size());

    connectionState = wifiUpdate;
    nowUs = 200000;
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    {
        SerialSRXL2 wrongPin(&tx, &rx, 1);
        send(wrongPin, 201000);
        TEST_ASSERT_TRUE(out.empty()); // GPIO3's early ACK does not describe GPIO1's bus.
    }
    nowUs = 210000;
    {
        SerialSRXL2 driver(&tx, &rx, 3);
        send(driver, 211000);
        TEST_ASSERT_EQUAL(14, out.size());
        TEST_ASSERT_EQUAL_HEX8(0xFF, uint8_t(out[4]));
        send(driver, 212216);
        const unsigned begins = uartStartup.begins;
        const unsigned resets = transportResets[0];
        for (uint32_t now = 232216; now < 3232216; now += 40000)
        {
            send(driver, now);
            assert_neutral(out, 1); // Discovery knowledge must not grant RF/throttle permission.
            TEST_ASSERT_EQUAL(0, uint8_t(out[out.size() - 12]));
            send(driver, now + 1390);
        }
        TEST_ASSERT_EQUAL(begins, uartStartup.begins);
        TEST_ASSERT_EQUAL(resets, transportResets[0]);
        connectionState = connected;
        uint32_t channels[16] = {};
        channels[2] = 992;
        nowUs = 3252216;
        deliver(driver, true, channels);
        deliver(driver, true, channels);
        send(driver, 3252216);
        assert_neutral(out, 0);
        TEST_ASSERT_EQUAL_HEX8(0x40, uint8_t(out[out.size() - 12]));
        send(driver, 3253606);
    }
    const size_t sent = out.size();
    nowUs = 3300000;
    SerialSRXL2 replacement(&tx, &rx, 3);
    send(replacement, 3301000);
    TEST_ASSERT_EQUAL(sent, out.size()); // The startup handoff is consumed only once.
}

void test_smart_startup_attaches_receive_without_driving_the_signal_pin()
{
    for (int8_t signal : {1, 3})
    {
        std::string in, out;
        BinaryStringStream rx(in), tx(out);
        SerialSRXL2 driver(&tx, &rx, signal);
        TEST_ASSERT_EQUAL_INT8(signal, uartStartup.rxPin);
        TEST_ASSERT_EQUAL_INT8(-1, uartStartup.txPin);
        TEST_ASSERT_EQUAL_UINT32(115200, uartStartup.baud);
        TEST_ASSERT_EQUAL_HEX32(SERIAL_8N1, uartStartup.format);
        TEST_ASSERT_FALSE(uartStartup.inverted);
        TEST_ASSERT_EQUAL(0, uartStartup.txBufferSize);
        TEST_ASSERT_EQUAL(1, uartStartup.rxThreshold);
        TEST_ASSERT_TRUE(out.empty());
    }
}

static void send(SerialSRXL2 &driver, uint32_t time)
{
    nowUs = time;
    driver.sendQueuedData(128);
}
static void input(SerialSRXL2 &driver, std::string &in, const uint8_t *data, size_t size, uint32_t time)
{
    nowUs = time;
    in.append(reinterpret_cast<const char *>(data), size);
    driver.processSerialInput();
}

static void deliver(SerialSRXL2 &driver, bool available, uint32_t *channels)
{
    std::memcpy(ChannelData, channels, sizeof(ChannelData));
    driver.sendRCFrame(available, false, channels);
}
static void establish(SerialSRXL2 &driver, std::string &in, std::string &out)
{
    // Model an ESC already advertising while the receiver starts listening.
    input(driver, in, hello, sizeof(hello), 1400);
    send(driver, 1600);
    TEST_ASSERT_EQUAL(14, out.size());
    send(driver, 2800);
    send(driver, 23000);
    send(driver, 24400);
    input(driver, in, esc, sizeof(esc), 24600);
    send(driver, 43000);
    send(driver, 44400);
    input(driver, in, esc, sizeof(esc), 44600);
    uint32_t channels[16] = {};
    channels[0] = 1811; channels[2] = 992;
    nowUs = 53000;
    deliver(driver, true, channels);
    send(driver, 53000);
    TEST_ASSERT_EQUAL(0xCD, uint8_t(out[out.size() - 15]));
    nowUs = 54000;
    deliver(driver, true, channels); // first cached callback was discarded
    input(driver, in, esc, sizeof(esc), 55000);
}
static void assert_neutral(const std::string &out, uint8_t command = 1)
{
    TEST_ASSERT_EQUAL(command, uint8_t(out[out.size() - 13]));
    TEST_ASSERT_EQUAL(0, uint8_t(out[out.size() - 4]));
    TEST_ASSERT_EQUAL(0x80, uint8_t(out[out.size() - 3]));
}

void test_aircraft_requires_fresh_low_ch3_on_both_ports()
{
    for (uint8_t port : {0, 1})
    {
        nowUs = 0;
        config.primary = port ? PROTOCOL_CRSF : PROTOCOL_SRXL2_AIR;
        config.secondary = port ? PROTOCOL_SERIAL1_SRXL2_AIR : PROTOCOL_SERIAL1_OFF;
        std::string in, out;
        BinaryStringStream rx(in), tx(out);
        SerialSRXL2 driver(&tx, &rx, port ? 14 : 1, port);
        establish(driver, in, out); // Supplies center CH3, which must not release aircraft throttle.
        TEST_ASSERT_EQUAL_HEX8(0xA0, uint8_t(out[14 + 12]));
        TEST_ASSERT_EQUAL_HEX8(0x2A, uint8_t(out[14 + 13]));
        auto check = [&](uint32_t time, uint16_t ch3, uint16_t expected, bool failsafe = false) {
            nowUs = time;
            ChannelData[2] = ch3;
            driver.sendRCFrame(true, false, ChannelData);
            const auto before = out.size();
            send(driver, time);
            TEST_ASSERT_EQUAL(before + 16, out.size());
            TEST_ASSERT_EQUAL(failsafe, uint8_t(out[before + 3]));
            TEST_ASSERT_EQUAL_HEX16(expected, uint8_t(out[before + 12]) | uint8_t(out[before + 13]) << 8);
            send(driver, time + 1400);
            input(driver, in, esc, sizeof(esc), time + 1600);
        };
        check(63000, 1811, 0x2AA0);
        check(83000, 192, 0x2AA0);
        check(103000, 992, 0x2AA0);
        check(123000, 191, 0x2AA0);
        check(143000, 992, 0x8000);
        check(163000, 1811, 0xD554);
        check(183000, CRSF_CHANNEL_VALUE_UNSET, 0x2AA0, true);
        check(203000, 1811, 0x2AA0);
        check(223000, 172, 0x2AA0);
        check(243000, 1811, 0xD554);
        SerialSRXL2::onRFReset();
        check(263000, 172, 0x2AA0, true); // Discard the pending callback after RF reset.
        check(283000, 1811, 0x2AA0);
        check(303000, 172, 0x2AA0);
        check(323000, 1811, 0xD554);
        check(423000, 1811, 0x2AA0); // Sample expired before the next poll.
        check(443000, 172, 0x2AA0);
        check(463000, 1811, 0xD554);
        input(driver, in, hello, sizeof(hello), 470000);
        send(driver, 470200);
        send(driver, 471600);
        check(492000, 1811, 0x2AA0);
        check(512000, 172, 0x2AA0);
        check(532000, 1811, 0xD554);
        send(driver, 632000); // No more RF frames arrive.
        TEST_ASSERT_EQUAL_HEX8(1, uint8_t(out[out.size() - 13]));
        TEST_ASSERT_EQUAL_HEX8(0xA0, uint8_t(out[out.size() - 4]));
        TEST_ASSERT_EQUAL_HEX8(0x2A, uint8_t(out[out.size() - 3]));
        send(driver, 633400);
        check(652000, 1811, 0x2AA0);
        check(672000, 191, 0x2AA0);
        check(692000, 1811, 0xD554);
        check(712000, 191, 0x2AA0); // Throttle cut after release.
    }
}

void test_adapter_ch3_and_all_inhibition_paths()
{
    for (unsigned reason = 0; reason < 5; ++reason)
    {
        std::string in, out;
        BinaryStringStream rx(in), tx(out);
        nowUs = 0;
        SerialSRXL2 driver(&tx, &rx, 1);
        establish(driver, in, out);
        uint32_t channels[16] = {};
        channels[0] = 172; channels[2] = 1811;
        nowUs = 63000;
        deliver(driver, true, channels);
        send(driver, 63000);
        TEST_ASSERT_EQUAL(0x54, uint8_t(out[out.size() - 4]));
        TEST_ASSERT_EQUAL(0xD5, uint8_t(out[out.size() - 3]));
        send(driver, 64500);
        if (reason == 0) connectionHasModelMatch = false;
        if (reason == 1) teamraceHasModelMatch = false;
        if (reason == 2) driver.setFailsafe(true);
        if (reason == 3) connectionState = disconnected;
        if (reason == 4) connectionState = wifiUpdate;
        send(driver, 73000);
        send(driver, 84500); // Complete the reserved telemetry reply window before safety TX.
        assert_neutral(out);
        connectionState = connected;
        connectionHasModelMatch = teamraceHasModelMatch = true;
    }
}

void test_adapter_missing_frames_do_not_refresh_cached_throttle()
{
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 1);
    establish(driver, in, out);
    uint32_t channels[16] = {};
    channels[2] = 1811;
    nowUs = 60000;
    deliver(driver, false, channels);
    send(driver, 154000); // 100 ms after the accepted neutral sample
    assert_neutral(out);
}

void test_adapter_missed_flag_sends_fade_until_sample_expires()
{
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 1);
    establish(driver, in, out);
    uint32_t channels[16] = {};
    channels[2] = 1811;
    nowUs = 63000;
    deliver(driver, true, channels);
    send(driver, 63000);
    send(driver, 64500);
    for (uint32_t time : {93000u, 123000u})
    {
        nowUs = time;
        driver.sendRCFrame(false, true, channels);
        const size_t before = out.size();
        send(driver, time);
        TEST_ASSERT_EQUAL(before + 14, out.size());
        TEST_ASSERT_EQUAL(0, uint8_t(out[before + 3]));
        const uint8_t noChannels[] = {0,0,0,0};
        TEST_ASSERT_EQUAL_UINT8_ARRAY(noChannels, reinterpret_cast<const uint8_t *>(out.data()) + before + 8, 4);
        send(driver, time + 1300);
    }
    nowUs = 163000;
    driver.sendRCFrame(false, true, channels);
    const size_t before = out.size();
    send(driver, 163000);
    TEST_ASSERT_EQUAL(before + 16, out.size());
    assert_neutral(out); // Missed callbacks cannot refresh the 100 ms sample deadline.
    input(driver, in, esc, sizeof(esc), 165000);
    nowUs = 173000;
    deliver(driver, true, channels);
    send(driver, 173000);
    send(driver, 183000);
    assert_neutral(out, 0); // Recovery still requires a fresh centered sample.
}

void test_missing_raw_ch3_is_not_an_extreme_throttle_snapshot()
{
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 1);
    establish(driver, in, out);
    uint32_t channels[16] = {};
    channels[2] = 1811;
    ChannelData[2] = 1811;
    nowUs = 63000;
    deliver(driver, true, channels);
    send(driver, 63000);
    send(driver, 64500);
    ChannelData[2] = CRSF_CHANNEL_VALUE_UNSET;
    channels[2] = CRSF_CHANNEL_VALUE_EXT_MIN; // unchanged upstream snapshot conversion
    nowUs = 70000;
    driver.sendRCFrame(true, false, channels);
    send(driver, 73000);
    send(driver, 84500);
    assert_neutral(out);
}

void test_adapter_real_crsf_payload_and_budget()
{
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 1);
    establish(driver, in, out);
    send(driver, 100000);
    TEST_ASSERT_EQUAL(1, capture.frames.size());
    const uint8_t wanted[] = {0,123,0,100,0,0,0,0};
    TEST_ASSERT_EQUAL(0x08, capture.frames[0][2]);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(wanted, capture.frames[0].data() + 3, 8);
    TEST_ASSERT_TRUE(srxl2BatterySensorDetected);
    send(driver, 199999);
    TEST_ASSERT_EQUAL(1, capture.frames.size());
    input(driver, in, battery, sizeof(battery), 200000);
    for (uint32_t time = 200001; time < 1000000; time += 100000) send(driver, time);
    bool found = false;
    for (const auto &frame : capture.frames)
    {
        if (frame[2] == 8 && frame[6] == 30)
        {
            TEST_ASSERT_EQUAL(0, frame[7]);
            TEST_ASSERT_EQUAL(4, frame[8]);
            TEST_ASSERT_EQUAL(0xD2, frame[9]);
            TEST_ASSERT_EQUAL(0, frame[10]);
            found = true;
        }
    }
    TEST_ASSERT_TRUE(found);
    send(driver, 2300000);
    TEST_ASSERT_FALSE(srxl2BatterySensorDetected);
}

void test_esc_sensors_reach_the_real_elrs_downlink_queue()
{
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 3);
    establish(driver, in, out);
    input(driver, in, cells, sizeof(cells), 60000);
    input(driver, in, battery, sizeof(battery), 70000);
    input(driver, in, identity, sizeof(identity), 80000);
    // Complete CRSF frames, including independently calculated DVB-S2 CRCs:
    // 12.3 V/3.0 A/1234 mAh; 123450 electrical RPM; 35/25/-10 C; 6 V BEC; cells.
    const uint8_t expected[][12] = {
        {0xC8,0x0A,0x08,0x00,0x7B,0x00,0x1E,0x00,0x04,0xD2,0x00,0x63},
        {0xC8,0x06,0x0C,0x00,0x01,0xE2,0x3A,0xA8},
        {0xC8,0x05,0x0D,0x00,0x01,0x5E,0xBF},
        {0xC8,0x05,0x0D,0x01,0x00,0xFA,0x82},
        {0xC8,0x05,0x0D,0x02,0xFF,0x9C,0x12},
        {0xC8,0x05,0x0E,0x81,0x17,0x70,0xBD},
        {0xC8,0x09,0x0E,0x00,0x10,0x01,0x10,0x02,0x10,0x03,0x95},
    };
    const uint8_t lengths[] = {12,8,7,7,7,7,11};
    uint8_t size = 0, queued[CRSF_MAX_PACKET_LEN];
    for (unsigned sensor = 0; sensor < 7; ++sensor)
    {
        send(driver, 100000 + sensor * 100000);
        TEST_ASSERT_TRUE(capture.GetNextPayload(&size, queued));
        TEST_ASSERT_EQUAL(lengths[sensor], size);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(expected[sensor], queued, size);
        TEST_ASSERT_FALSE(capture.GetNextPayload(&size, queued));
    }
}

void test_adapter_voltage_fallback_and_sentinel_suppression()
{
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 1);
    establish(driver, in, out);
    uint8_t voltageOnly[22];
    std::memcpy(voltageOnly, esc, sizeof(esc));
    for (unsigned i = 6; i < 20; ++i) voltageOnly[i] = 0xFF;
    voltageOnly[8] = 4; voltageOnly[9] = 0xD2;
    uint16_t crc = SRXL2::crc16(voltageOnly, 20);
    voltageOnly[20] = crc >> 8; voltageOnly[21] = crc;
    input(driver, in, voltageOnly, sizeof(voltageOnly), 70000);
    send(driver, 100000);
    const uint8_t wanted[] = {130,0x30,0x34};
    TEST_ASSERT_EQUAL(1, capture.frames.size());
    TEST_ASSERT_EQUAL(0x0E, capture.frames[0][2]);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(wanted, capture.frames[0].data() + 3, 3);
    TEST_ASSERT_FALSE(srxl2BatterySensorDetected);
}

void test_voltage_fallback_and_receiver_voltage_keep_separate_queue_entries()
{
    for (bool receiverFirst : {false, true})
    {
        nowUs = 0;
        capture.frames.clear();
        std::string in, out;
        BinaryStringStream rx(in), tx(out);
        SerialSRXL2 driver(&tx, &rx, 1);
        establish(driver, in, out);
        uint8_t voltageOnly[22];
        std::memcpy(voltageOnly, esc, sizeof(esc));
        for (unsigned i = 6; i < 20; ++i) voltageOnly[i] = 0xFF;
        voltageOnly[8] = 4; voltageOnly[9] = 0xD2;
        const uint16_t crc = SRXL2::crc16(voltageOnly, 20);
        voltageOnly[20] = crc >> 8; voltageOnly[21] = crc;
        input(driver, in, voltageOnly, sizeof(voltageOnly), 70000);

        uint8_t analog[] = {0,0,0,128,0x1A,0xF4,0}; // Receiver ADC: 6.900 V.
        auto header = reinterpret_cast<crsf_header_t *>(analog);
        crsfRouter.SetHeaderAndCrc(header, CRSF_FRAMETYPE_CELLS, CRSF_FRAME_SIZE(3));
        if (receiverFirst) crsfRouter.deliverMessageTo(CRSF_ADDRESS_RADIO_TRANSMITTER, header);
        send(driver, 100000);
        if (!receiverFirst) crsfRouter.deliverMessageTo(CRSF_ADDRESS_RADIO_TRANSMITTER, header);

        uint8_t size = 0, queued[CRSF_MAX_PACKET_LEN];
        bool foundReceiver = false, foundPack = false;
        unsigned packets = 0;
        while (capture.GetNextPayload(&size, queued))
        {
            ++packets;
            TEST_ASSERT_EQUAL(7, size);
            TEST_ASSERT_EQUAL(CRSF_FRAMETYPE_CELLS, queued[2]);
            foundReceiver |= queued[3] == 128 && queued[4] == 0x1A && queued[5] == 0xF4;
            foundPack |= queued[3] != 128 && queued[3] != 129 && queued[4] == 0x30 && queued[5] == 0x34;
        }
        TEST_ASSERT_EQUAL(2, packets);
        TEST_ASSERT_TRUE(foundReceiver && foundPack);
    }
}

void test_other_battery_detection_survives_srxl2_startup_expiry_and_removal()
{
    for (uint8_t port : {0, 1})
    {
        for (bool detectedAtStartup : {false, true})
        {
            nowUs = 0;
            config.primary = port == 0 ? PROTOCOL_SRXL2 : PROTOCOL_CRSF;
            config.secondary = port == 1 ? PROTOCOL_SERIAL1_SRXL2 : PROTOCOL_SERIAL1_CRSF;
            crsfBatterySensorDetected = detectedAtStartup;
            {
                std::string in, out;
                BinaryStringStream rx(in), tx(out);
                SerialSRXL2 driver(&tx, &rx, port == 0 ? 3 : 14, port);
                TEST_ASSERT_EQUAL(detectedAtStartup, crsfBatterySensorDetected);
                TEST_ASSERT_FALSE(srxl2BatterySensorDetected);
                crsfBatterySensorDetected = true; // A battery frame arrives on the other serial port.
                send(driver, 1000);
                TEST_ASSERT_TRUE(crsfBatterySensorDetected);
                establish(driver, in, out);
                send(driver, 100000);
                TEST_ASSERT_TRUE(srxl2BatterySensorDetected);
                TEST_ASSERT_TRUE(crsfBatterySensorDetected);
                send(driver, 2300000);
                TEST_ASSERT_FALSE(srxl2BatterySensorDetected);
                TEST_ASSERT_TRUE(crsfBatterySensorDetected);
                input(driver, in, esc, sizeof(esc), 2300100);
                send(driver, 2300200);
                TEST_ASSERT_TRUE(srxl2BatterySensorDetected);
            }
            TEST_ASSERT_FALSE(srxl2BatterySensorDetected);
            TEST_ASSERT_TRUE(crsfBatterySensorDetected);
        }
    }
}

void test_rf_resync_drops_stale_callback_without_changing_core_latches()
{
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 1);
    establish(driver, in, out);
    uint32_t channels[16] = {};
    channels[2] = 1811;
    nowUs = 63000;
    deliver(driver, true, channels);
    send(driver, 63000);
    send(driver, 64500);
    connectionState = tentative;
    SerialSRXL2::onRFReset();
    for (auto &channel : ChannelData) channel = CRSF_CHANNEL_VALUE_UNSET;
    connectionHasModelMatch = false;
    // GotConnection runs before any adapter callback can observe tentative.
    connectionState = connected;
    connectionHasModelMatch = true;
    // Upstream's pending flag remains true; its snapshot substitutes minimum.
    channels[2] = CRSF_CHANNEL_VALUE_EXT_MIN;
    nowUs = 70000;
    driver.sendRCFrame(true, false, channels);
    send(driver, 73000);
    send(driver, 84500);
    assert_neutral(out); // cached motion must already be revoked
    send(driver, 86000);
    channels[2] = 992;
    nowUs = 90000;
    deliver(driver, true, channels);
    channels[2] = 1811;
    nowUs = 91000;
    deliver(driver, true, channels);
    send(driver, 104500);
    TEST_ASSERT_EQUAL(0x54, uint8_t(out[out.size() - 4]));
    TEST_ASSERT_EQUAL(0xD5, uint8_t(out[out.size() - 3]));
}

void test_late_receive_hardware_and_partial_reply_block_transmit()
{
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 1);
    establish(driver, in, out);
    send(driver, 153000); // telemetry grant
    send(driver, 154400);
    const size_t written = out.size();
    uartReceiving = true; // receive start bit/FSM, no completed byte yet
    send(driver, 163000);
    TEST_ASSERT_EQUAL(written, out.size());
    uartReceiving = false;
    send(driver, 163173);
    TEST_ASSERT_EQUAL(written, out.size());
    in.append(reinterpret_cast<const char *>(esc), 3); // delayed FIFO delivery
    send(driver, 163174);
    TEST_ASSERT_EQUAL(written, out.size());
    nowUs = 163200;
    driver.processSerialInput();
    send(driver, 164000);
    TEST_ASSERT_EQUAL(written, out.size());
    input(driver, in, esc + 3, sizeof(esc) - 3, 164100);
    send(driver, 164273);
    TEST_ASSERT_EQUAL(written, out.size());
    send(driver, 164274);
    TEST_ASSERT_EQUAL(written + 16, out.size());
}

void test_first_pending_neutral_after_rf_reset_cannot_release_motion()
{
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 1);
    establish(driver, in, out);
    uint32_t channels[16] = {};
    channels[2] = 1811;
    nowUs = 63000;
    deliver(driver, true, channels);
    send(driver, 63000);
    send(driver, 64500);
    SerialSRXL2::onRFReset();
    channels[2] = 992;
    nowUs = 66000;
    deliver(driver, true, channels); // a stale pending callback must be discarded
    channels[2] = 1811;
    nowUs = 67000;
    deliver(driver, true, channels);
    send(driver, 73000);
    send(driver, 84500);
    assert_neutral(out, 0);
    send(driver, 86000);
    input(driver, in, esc, sizeof(esc), 88000);
    channels[2] = 992;
    nowUs = 90000;
    deliver(driver, true, channels);
    channels[2] = 1811;
    nowUs = 91000;
    deliver(driver, true, channels);
    send(driver, 104500);
    TEST_ASSERT_EQUAL(0x54, uint8_t(out[out.size() - 4]));
    TEST_ASSERT_EQUAL(0xD5, uint8_t(out[out.size() - 3]));
}

void test_live_driver_revokes_motion_when_another_protocol_is_selected()
{
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 1);
    establish(driver, in, out);
    uint32_t channels[16] = {};
    channels[2] = 1811;
    nowUs = 63000;
    deliver(driver, true, channels);
    send(driver, 63000);
    send(driver, 64500);

    // Core can select MAVLink and defer replacing this object for 100 ms.
    // A complete RF resync can occur before our callback, with no SRXL2 hook.
    config.primary = PROTOCOL_CRSF;
    send(driver, 73000);
    send(driver, 84500);
    assert_neutral(out);
    send(driver, 86000);
    config.primary = PROTOCOL_SRXL2;
    nowUs = 90000;
    deliver(driver, true, channels);
    send(driver, 104500);
    assert_neutral(out, 0); // changing back does not restore an old release latch
    send(driver, 106000);
    input(driver, in, esc, sizeof(esc), 108000);
    channels[2] = 992;
    nowUs = 110000;
    deliver(driver, true, channels);
    channels[2] = 1811;
    nowUs = 111000;
    deliver(driver, true, channels);
    send(driver, 124500);
    TEST_ASSERT_EQUAL(0x54, uint8_t(out[out.size() - 4]));
    TEST_ASSERT_EQUAL(0xD5, uint8_t(out[out.size() - 3]));
}

void test_tx_interrupt_releases_bus_while_main_loop_is_suspended()
{
    class WireStream : public BinaryStringStream
    {
    public:
        using BinaryStringStream::BinaryStringStream;
        bool wroteWithoutDrive = false;
        size_t write(const uint8_t *bytes, size_t size) override
        {
            wroteWithoutDrive |= !busDriving;
            const size_t written = BinaryStringStream::write(bytes, size);
            // Hardware finishes and the ESC replies before write() returns.
            drainBusTransmit();
            return written;
        }
    };
    std::string in, out;
    BinaryStringStream rx(in);
    WireStream tx(out);
    SerialSRXL2 driver(&tx, &rx, 1);
    immediateReplyInput = &in;
    immediateReply.assign(reinterpret_cast<const char *>(hello), sizeof(hello));
    send(driver, 50000);
    immediateReplyInput = nullptr;
    TEST_ASSERT_FALSE(tx.wroteWithoutDrive);
    TEST_ASSERT_TRUE(txDrained);
    TEST_ASSERT_FALSE(releasedBeforeDrain);
    TEST_ASSERT_FALSE(busDriving);
    TEST_ASSERT_FALSE(replyBlocked);
    driver.processSerialInput(); // Reply already buffered when the last stop bit ended.
    send(driver, 50174);
    TEST_ASSERT_EQUAL(28, out.size());
    TEST_ASSERT_EQUAL_UINT8(0xFF, uint8_t(out[18])); // Accepted ESC hello causes a broadcast.
}

void test_split_echo_and_buffered_reply_survive_delayed_tx_done_callback()
{
    for (unsigned split = 0; split <= 16; ++split)
    {
        for (uint32_t delay : {0u, 4000u})
        {
            std::string in, out;
            BinaryStringStream rx(in), tx(out);
            nowUs = 0;
            autoTxDone = true;
            SerialSRXL2 driver(&tx, &rx, 1);
            establish(driver, in, out);
            uint32_t channels[16] = {};
            channels[2] = 198; // This grant's independently calculated CRC is 36 A6.
            nowUs = 153000;
            deliver(driver, true, channels);
            autoTxDone = false; // Hardware FIFO/shifter remains busy during the echo prefix.
            const size_t before = out.size();
            send(driver, 153000);
            TEST_ASSERT_EQUAL(before + 16, out.size());
            const std::string echo = out.substr(before);
            TEST_ASSERT_EQUAL_HEX8(0x40, uint8_t(echo[4]));
            TEST_ASSERT_EQUAL_HEX8(0x36, uint8_t(echo[14]));
            TEST_ASSERT_EQUAL_HEX8(0xA6, uint8_t(echo[15]));
            input(driver, in, reinterpret_cast<const uint8_t *>(echo.data()), split, 154000);
            TEST_ASSERT_TRUE(busDriving);
            nowUs = 154390;
            drainBusTransmit(); // TX_DONE releases GPIO while the main loop is suspended.
            TEST_ASSERT_FALSE(busDriving);
            TEST_ASSERT_FALSE(releasedBeforeDrain);
            in.append(echo.data() + split, echo.size() - split);
            in.append(reinterpret_cast<const char *>(hello), sizeof(hello));
            nowUs = 154390 + delay;
            driver.processSerialInput(); // Contiguous wire bytes may wait >2500 us for this callback.
            send(driver, nowUs + 173);
            TEST_ASSERT_EQUAL(before + 16, out.size());
            send(driver, nowUs + 1);
            TEST_ASSERT_EQUAL(before + 30, out.size());
            TEST_ASSERT_EQUAL_HEX8(0xFF, uint8_t(out[out.size() - 10]));
            drainBusTransmit();
        }
    }
}

void test_adapter_preserves_delayed_genuine_reply_after_complete_echo()
{
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 1);
    send(driver, 50000);
    nowUs = 51216;
    drainBusTransmit();
    in.append(out); // Complete outgoing echo has reached the UART0 buffer.
    in.append(reinterpret_cast<const char *>(hello), 4);
    nowUs = 51400;
    driver.processSerialInput();
    input(driver, in, hello + 4, sizeof(hello) - 4, 55400); // Late callback, contiguous wire reply.
    send(driver, 55573);
    TEST_ASSERT_EQUAL(14, out.size());
    send(driver, 55574);
    TEST_ASSERT_EQUAL(28, out.size());
    TEST_ASSERT_EQUAL_HEX8(0xFF, uint8_t(out[18]));
}

void test_secondary_startup_fifo_prefix_and_handoff_match_port_and_pin()
{
    const uint8_t announcement[] = {0xA6,0x21,14,0x40,0,10,0,0,0,0,0,1,0x38,0x4E};
    nowUs = 50000;
    uartReceiving = true;
    std::string bootIn, bootOut;
    BinaryStringStream bootRx(bootIn);
    StartupTxStream bootTx(bootOut);
    listenForEarlyESC(bootRx, bootTx, 0x12345678, startupState, 1, 14, announcement, sizeof(announcement));
    TEST_ASSERT_EQUAL(14, bootOut.size());
    TEST_ASSERT_EQUAL_UINT32(51000, bootTx.startedUs);
    TEST_ASSERT_FALSE(busDriving);
    connectionState = wifiUpdate;
    uartReceiving = false;
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    nowUs = 200000;
    {
        SerialSRXL2 wrongPort(&tx, &rx, 14, 0);
        send(wrongPort, 201000);
        TEST_ASSERT_TRUE(out.empty());
    }
    nowUs = 210000;
    {
        SerialSRXL2 wrongPin(&tx, &rx, 15, 1);
        send(wrongPin, 211000);
        TEST_ASSERT_TRUE(out.empty());
    }
    nowUs = 220000;
    {
        SerialSRXL2 driver(&tx, &rx, 14, 1);
        send(driver, 221000);
        TEST_ASSERT_EQUAL(14, out.size());
        TEST_ASSERT_EQUAL_HEX8(0xFF, uint8_t(out[4]));
        send(driver, 222216);
        send(driver, 242216);
        assert_neutral(out);
    }
    const size_t written = out.size();
    nowUs = 300000;
    SerialSRXL2 replacement(&tx, &rx, 14, 1);
    send(replacement, 301000);
    TEST_ASSERT_EQUAL(written, out.size());
}

void test_secondary_startup_rejects_a_corrupt_fifo_prefix()
{
    uint8_t corrupt[] = {0xA6,0x21,14,0x40,0,10,0,0,0,0,0,1,0x38,0x4F};
    nowUs = 50000;
    std::string in, out;
    BinaryStringStream rx(in);
    StartupTxStream tx(out);
    listenForEarlyESC(rx, tx, 0x12345678, startupState, 1, 14, corrupt, sizeof(corrupt));
    TEST_ASSERT_TRUE(out.empty());
    TEST_ASSERT_EQUAL(0, startupState.ackEndUs);
    TEST_ASSERT_EQUAL_UINT32(300000, nowUs);
}

void test_secondary_uses_its_uart_and_ignores_primary_receive_activity()
{
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 14, 1);
    TEST_ASSERT_EQUAL(0, uartStartup.begins);
    TEST_ASSERT_EQUAL(1, uartStartup1.begins);
    TEST_ASSERT_EQUAL_INT8(14, uartStartup1.rxPin);
    TEST_ASSERT_EQUAL_INT8(-1, uartStartup1.txPin);
    TEST_ASSERT_EQUAL(115200, uartStartup1.baud);
    uartReceiving = true;
    send(driver, 50000);
    TEST_ASSERT_EQUAL(14, out.size());
    send(driver, 51216);
    secondaryReceiving = true;
    send(driver, 100000);
    TEST_ASSERT_EQUAL(14, out.size());
    secondaryReceiving = false;
    send(driver, 100173);
    TEST_ASSERT_EQUAL(14, out.size());
    send(driver, 100174);
    TEST_ASSERT_EQUAL(28, out.size());
    TEST_ASSERT_FALSE(releasedBeforeDrain);
}

void test_secondary_preserves_neutral_and_all_inhibition_paths()
{
    for (unsigned reason = 0; reason < 7; ++reason)
    {
        nowUs = 0;
        connectionState = connected;
        connectionHasModelMatch = teamraceHasModelMatch = true;
        config.primary = PROTOCOL_CRSF;
        config.secondary = PROTOCOL_SERIAL1_SRXL2;
        uartReceiving = true; // Busy CRSF UART0 must not delay the Smart bus.
        std::string in, out;
        BinaryStringStream rx(in), tx(out);
        SerialSRXL2 driver(&tx, &rx, 14, 1);
        establish(driver, in, out);
        uint32_t channels[16] = {};
        channels[2] = 1811;
        nowUs = 63000;
        deliver(driver, true, channels);
        send(driver, 63000);
        TEST_ASSERT_EQUAL_HEX8(0xD5, uint8_t(out[out.size() - 3]));
        send(driver, 64500);
        if (reason == 0) connectionHasModelMatch = false;
        if (reason == 1) teamraceHasModelMatch = false;
        if (reason == 2) driver.setFailsafe(true);
        if (reason == 3) connectionState = wifiUpdate;
        if (reason == 4) config.secondary = PROTOCOL_SERIAL1_CRSF;
        if (reason == 5) ChannelData[2] = CRSF_CHANNEL_VALUE_UNSET;
        if (reason == 6) SerialSRXL2::onRFReset();
        send(driver, 73000);
        send(driver, 84500);
        assert_neutral(out);
        TEST_ASSERT_EQUAL(0, uartStartup.begins);
    }
}

void test_srxl2_input_passes_only_bytes_returned_by_the_stream()
{
    class ShortReadStream : public StringStream
    {
    public:
        using StringStream::StringStream;
        int available() override { return 4; }
    };
    class Receiver : public SerialSRXL2
    {
    public:
        using SerialSRXL2::SerialSRXL2;
        uint16_t received = 0;
        void processBytes(uint8_t *, uint16_t size) override { received = size; }
    };
    std::string bytes = "A";
    ShortReadStream stream(bytes);
    Receiver receiver(&stream, &stream, 1);
    receiver.processSerialInput();
    TEST_ASSERT_EQUAL(1, receiver.received);
    receiver.processSerialInput();
    TEST_ASSERT_EQUAL(0, receiver.received);
}

void test_rejected_owner_leaves_uart_irq_input_and_telemetry_with_first_owner()
{
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    {
        SerialSRXL2 first(&tx, &rx, 1);
        TEST_ASSERT_TRUE(SerialSRXL2::ownsPort(0));
        TEST_ASSERT_FALSE(SerialSRXL2::ownsPort(1));
        establish(first, in, out);
        send(first, 100000);
        TEST_ASSERT_TRUE(srxl2BatterySensorDetected);
        auto handler = txDoneInterrupt;
        auto argument = txDoneArgument;
        const size_t written = out.size();
        in.append(reinterpret_cast<const char *>(hello), sizeof(hello));
        {
            SerialSRXL2 rejected(&tx, &rx, 14, 1);
            TEST_ASSERT_EQUAL(0, uartStartup1.begins);
            TEST_ASSERT_TRUE(srxl2BatterySensorDetected);
            rejected.processSerialInput();
            TEST_ASSERT_EQUAL(sizeof(hello), rx.available());
            send(rejected, 110000);
            TEST_ASSERT_EQUAL(written, out.size());
            TEST_ASSERT_TRUE(srxl2BatterySensorDetected);
        }
        TEST_ASSERT_TRUE(txDoneInterrupt == handler && txDoneArgument == argument);
        TEST_ASSERT_TRUE(srxl2BatterySensorDetected);
        first.processSerialInput();
        TEST_ASSERT_EQUAL(0, rx.available());
        send(first, 111000);
        TEST_ASSERT_GREATER_THAN(written, out.size());
    }
    TEST_ASSERT_FALSE(srxl2BatterySensorDetected);
    TEST_ASSERT_TRUE(txDoneInterrupt == nullptr);
    TEST_ASSERT_FALSE(SerialSRXL2::ownsPort(0));
    nowUs = 200000;
    SerialSRXL2 replacement(&tx, &rx, 14, 1);
    TEST_ASSERT_TRUE(SerialSRXL2::ownsPort(1));
    TEST_ASSERT_EQUAL(1, uartStartup1.begins);
    const size_t written = out.size();
    send(replacement, 250000);
    TEST_ASSERT_EQUAL(written + 14, out.size());
}

void test_failed_irq_allocation_is_inert_and_releases_its_receive_uart()
{
    std::string in(reinterpret_cast<const char *>(hello), sizeof(hello)), out;
    BinaryStringStream rx(in), tx(out);
    crsfBatterySensorDetected = true;
    irqAllocationSucceeds = false;
    SerialSRXL2 failed(&tx, &rx, 1);
    TEST_ASSERT_EQUAL(1, uartStartup.ends);
    failed.processSerialInput();
    send(failed, 50000);
    TEST_ASSERT_EQUAL(sizeof(hello), rx.available());
    TEST_ASSERT_TRUE(out.empty());
    TEST_ASSERT_TRUE(crsfBatterySensorDetected);
    irqAllocationSucceeds = true;
    SerialSRXL2 replacement(&tx, &rx, 1);
    replacement.processSerialInput();
    TEST_ASSERT_EQUAL(0, rx.available());
    send(replacement, 50174);
    TEST_ASSERT_EQUAL(14, out.size());
}

void test_airport_masks_only_the_primary_control_permission()
{
    firmwareOptions.is_airport = true;
    config.primary = PROTOCOL_CRSF;
    config.secondary = PROTOCOL_SERIAL1_SRXL2;
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 14, 1);
    establish(driver, in, out);
    uint32_t channels[16] = {};
    channels[2] = 1811;
    nowUs = 63000;
    deliver(driver, true, channels);
    send(driver, 63000);
    TEST_ASSERT_EQUAL_HEX8(0xD5, uint8_t(out[out.size() - 3]));
}

void test_failed_receive_startup_is_inert_and_preserves_handoff_for_replacement()
{
    for (uint8_t port : {0, 1})
    {
        const int8_t pin = port == 0 ? 3 : 14;
        auto &uart = port == 0 ? uartStartup : uartStartup1;
        config.primary = port == 0 ? PROTOCOL_SRXL2 : PROTOCOL_CRSF;
        config.secondary = port == 1 ? PROTOCOL_SERIAL1_SRXL2 : PROTOCOL_SERIAL1_OFF;
        startupState = SRXL2StartupState();
        startupState.port = port;
        startupState.pin = pin;
        startupState.ackEndUs = 1000;
        nowUs = 2000;
        crsfBatterySensorDetected = true;
        uart.beginSucceeds = false;
        std::string in(reinterpret_cast<const char *>(hello), sizeof(hello)), out;
        BinaryStringStream rx(in), tx(out);
        SerialSRXL2 failed(&tx, &rx, pin, port);
        failed.processSerialInput();
        send(failed, 50000);
        TEST_ASSERT_EQUAL(sizeof(hello), rx.available());
        TEST_ASSERT_TRUE(out.empty());
        TEST_ASSERT_TRUE(txDoneInterrupt == nullptr);
        TEST_ASSERT_EQUAL(1, uart.ends);
        TEST_ASSERT_TRUE(crsfBatterySensorDetected);
        TEST_ASSERT_FALSE(startupState.handedOff);

        uart.beginSucceeds = true;
        nowUs = 55000;
        SerialSRXL2 replacement(&tx, &rx, pin, port);
        TEST_ASSERT_TRUE(startupState.handedOff);
        TEST_ASSERT_TRUE(txDoneInterrupt != nullptr);
        replacement.processSerialInput();
        TEST_ASSERT_EQUAL(0, rx.available());
        send(replacement, 55174);
        TEST_ASSERT_EQUAL(14, out.size());
        send(replacement, 56390);
    }
}

static const uint8_t hello400[] = {0xA6,0x21,14,0x40,0x21,10,1,0,0x11,0x22,0x33,0x44,0x8C,0x47};
static const uint8_t announce400[] = {0xA6,0x21,14,0x40,0,10,1,0,0x11,0x22,0x33,0x44,0xB0,0xFC};
static const uint8_t announceSlow[] = {0xA6,0x21,14,0x40,0,10,0,0,0x11,0x22,0x33,0x44,0xF5,0x5C};

static void selectSmartPort(uint8_t port)
{
    config.primary = port ? PROTOCOL_CRSF : PROTOCOL_SRXL2;
    config.secondary = port ? PROTOCOL_SERIAL1_SRXL2 : PROTOCOL_SERIAL1_OFF;
    uartStartup = uartStartup1 = UartStartupSpy();
    startupState = SRXL2StartupState();
    nowUs = 0;
    txBaud = 115200;
    unsafeBaudChange = false;
}

void test_fast_adapter_changes_rate_after_final_stop_bit_on_either_port()
{
    for (uint8_t port : {0, 1})
    {
        selectSmartPort(port);
        std::string in, out;
        BinaryStringStream rx(in), tx(out);
        SerialSRXL2 driver(&tx, &rx, port ? 14 : 3, port);
        auto &uart = port ? uartStartup1 : uartStartup;
        auto &other = port ? uartStartup : uartStartup1;
        input(driver, in, hello400, sizeof(hello400), 1400);
        autoTxDone = false;
        send(driver, 1600);
        TEST_ASSERT_EQUAL(14, out.size());
        TEST_ASSERT_EQUAL_HEX8(0xFF, uint8_t(out[4]));
        TEST_ASSERT_EQUAL_HEX8(1, uint8_t(out[6]));
        send(driver, 2800);
        TEST_ASSERT_EQUAL(115200, uart.baud);
        TEST_ASSERT_EQUAL(0, uart.updates);
        nowUs = 2816;
        drainBusTransmit();
        TEST_ASSERT_FALSE(busDriving);
        TEST_ASSERT_EQUAL(115200, uart.baud); // ISR only releases; task applies the rate.
        in.append(out); // Complete old-rate echo, already buffered before the callback.
        in.append(reinterpret_cast<const char *>(esc), sizeof(esc));
        nowUs = 7000;
        driver.processSerialInput();
        TEST_ASSERT_EQUAL(400000, uart.baud);
        TEST_ASSERT_EQUAL(400000, txBaud);
        TEST_ASSERT_EQUAL(1, uart.updates);
        TEST_ASSERT_EQUAL(0, other.updates);
        TEST_ASSERT_FALSE(unsafeBaudChange);
        TEST_ASSERT_EQUAL(1, uart.begins);
        TEST_ASSERT_EQUAL(0, uart.ends);
        TEST_ASSERT_EQUAL(0, rx.available());
        autoTxDone = true;
        uint32_t channels[16] = {};
        channels[2] = 992;
        nowUs = 8000;
        deliver(driver, true, channels);
        deliver(driver, true, channels);
        send(driver, 30000);
        TEST_ASSERT_EQUAL(30, out.size());
        TEST_ASSERT_EQUAL_HEX8(0x40, uint8_t(out[18]));
        assert_neutral(out, 0);
        TEST_ASSERT_FALSE(srxl2BatterySensorDetected); // The old-rate batch supplied no measurements.
        immediateReplyInput = &in;
        immediateReply.assign(reinterpret_cast<const char *>(esc), sizeof(esc));
        send(driver, 30400);
        immediateReplyInput = nullptr;
        driver.processSerialInput(); // A genuine same-rate immediate reply must survive.
        nowUs = 30600;
        driver.sendQueuedData(0);
        TEST_ASSERT_TRUE(srxl2BatterySensorDetected);
        TEST_ASSERT_EQUAL(1, uart.updates);
        TEST_ASSERT_FALSE(replyBlocked);
    }
}

void test_default_adapter_does_not_change_rate_or_flush_immediate_reply()
{
    for (uint8_t port : {0, 1})
    {
        selectSmartPort(port);
        std::string in, out;
        BinaryStringStream rx(in), tx(out);
        SerialSRXL2 driver(&tx, &rx, port ? 14 : 3, port);
        input(driver, in, hello, sizeof(hello), 1400);
        send(driver, 1600);
        immediateReplyInput = &in;
        immediateReply.assign(reinterpret_cast<const char *>(hello), sizeof(hello));
        send(driver, 2816);
        immediateReplyInput = nullptr;
        driver.processSerialInput();
        TEST_ASSERT_EQUAL(115200, (port ? uartStartup1 : uartStartup).baud);
        TEST_ASSERT_EQUAL(0, uartStartup.updates + uartStartup1.updates);
        send(driver, 3000);
        TEST_ASSERT_EQUAL(28, out.size()); // Preserved default-rate re-finalization.
        TEST_ASSERT_EQUAL_HEX8(0, uint8_t(out[20]));
    }
}

void test_early_fast_capability_survives_handoff_without_duplicate_reply()
{
    for (uint8_t port : {0, 1})
    {
      for (uint8_t downgrade : {0, 1, 2})
      {
        selectSmartPort(port);
        nowUs = 50000;
        std::string bootIn(reinterpret_cast<const char *>(announce400), sizeof(announce400)), bootOut;
        BinaryStringStream bootRx(bootIn);
        StartupTxStream bootTx(bootOut);
        startupInput = &bootIn;
        startupReply = downgrade == 1 ? std::string(reinterpret_cast<const char *>(announceSlow), sizeof(announceSlow)) :
            downgrade == 2 ? std::string(reinterpret_cast<const char *>(hello), sizeof(hello)) : std::string();
        const int8_t signal = port ? 14 : 3;
        listenForEarlyESC(bootRx, bootTx, 0x12345678, startupState, port, signal);
        TEST_ASSERT_EQUAL(14, bootOut.size());
        TEST_ASSERT_EQUAL_HEX8(1, uint8_t(bootOut[6]));
        startupInput = nullptr;
        nowUs = 200000;
        std::string in, out;
        BinaryStringStream rx(in), tx(out);
        SerialSRXL2 driver(&tx, &rx, signal, port);
        send(driver, 201000);
        TEST_ASSERT_EQUAL(14, out.size());
        TEST_ASSERT_EQUAL_HEX8(0xFF, uint8_t(out[4]));
        TEST_ASSERT_EQUAL(downgrade ? 0 : 1, uint8_t(out[6]));
        send(driver, 202216);
        TEST_ASSERT_EQUAL(downgrade ? 115200 : 400000, (port ? uartStartup1 : uartStartup).baud);
      }
    }
}

void test_buffered_fast_reply_is_consumed_before_health_timeout()
{
    selectSmartPort(0);
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 3);
    input(driver, in, hello400, sizeof(hello400), 1400);
    send(driver, 1600);
    send(driver, 2816);
    input(driver, in, esc, sizeof(esc), 2002816);
    send(driver, 2052816);
    TEST_ASSERT_EQUAL(400000, uartStartup.baud);
    TEST_ASSERT_EQUAL(1, uartStartup.updates);
}

void test_fast_adapter_preserves_link_through_inhibition_and_rearms_safely()
{
    for (uint8_t port : {0, 1})
    {
      for (unsigned reason = 0; reason < 6; ++reason)
      {
        selectSmartPort(port);
        autoTxDone = true;
        connectionState = connected;
        connectionHasModelMatch = teamraceHasModelMatch = true;
        ChannelData[2] = 992;
        std::string in, out;
        BinaryStringStream rx(in), tx(out);
        SerialSRXL2 driver(&tx, &rx, port ? 14 : 3, port);
        input(driver, in, hello400, sizeof(hello400), 1400);
        send(driver, 1600);
        send(driver, 2816);
        TEST_ASSERT_EQUAL(400000, (port ? uartStartup1 : uartStartup).baud);
        uint32_t channels[16] = {};
        channels[2] = 992;
        nowUs = 5000;
        deliver(driver, true, channels);
        deliver(driver, true, channels);
        send(driver, 23000);
        send(driver, 23400);
        input(driver, in, esc, sizeof(esc), 55000);
        if (reason == 0) connectionState = disconnected;
        if (reason == 1) connectionHasModelMatch = false;
        if (reason == 2) teamraceHasModelMatch = false;
        if (reason == 3) ChannelData[2] = CRSF_CHANNEL_VALUE_UNSET;
        if (reason == 4) driver.setFailsafe(true);
        if (reason == 5) SerialSRXL2::onRFReset();
        auto &uart = port ? uartStartup1 : uartStartup;
        const unsigned begins = uart.begins;
        const unsigned resets = transportResets[port];
        for (uint32_t now = 56000; now < 5056000; now += 40000)
        {
            send(driver, now);
            assert_neutral(out);
            TEST_ASSERT_EQUAL(0, uint8_t(out[out.size() - 12]));
            send(driver, now + 400);
        }
        const size_t sent = out.size();
        nowUs = 5056000;
        driver.sendQueuedData(0);
        TEST_ASSERT_EQUAL(400000, uart.baud);
        TEST_ASSERT_EQUAL(begins, uart.begins);
        TEST_ASSERT_EQUAL(resets, transportResets[port]);
        TEST_ASSERT_EQUAL(sent, out.size());
        TEST_ASSERT_FALSE(busDriving);
        connectionState = connected;
        connectionHasModelMatch = teamraceHasModelMatch = true;
        driver.setFailsafe(false);
        channels[2] = 1811;
        nowUs = 5076000;
        deliver(driver, true, channels);
        deliver(driver, true, channels);
        send(driver, 5076000);
        assert_neutral(out, 0);
        TEST_ASSERT_EQUAL_HEX8(0x40, uint8_t(out[out.size() - 12]));
        send(driver, 5076400);
        input(driver, in, esc, sizeof(esc), 5076600);
        channels[2] = 992;
        nowUs = 5077000;
        deliver(driver, true, channels);
        channels[2] = 1811;
        nowUs = 5078000;
        deliver(driver, true, channels);
        send(driver, 5096000);
        TEST_ASSERT_EQUAL_HEX8(0x54, uint8_t(out[out.size() - 4]));
        TEST_ASSERT_EQUAL_HEX8(0xD5, uint8_t(out[out.size() - 3]));
        send(driver, 5096400);
      }
    }
}

void test_master_recreation_starts_slow_and_requires_new_neutral()
{
    for (uint8_t port : {0, 1})
    {
        selectSmartPort(port);
        connectionState = connected;
        connectionHasModelMatch = teamraceHasModelMatch = true;
        uint32_t channels[16] = {};
        channels[2] = 992;
        std::string firstIn, firstOut;
        BinaryStringStream firstRx(firstIn), firstTx(firstOut);
        auto &uart = port ? uartStartup1 : uartStartup;
        const int8_t signal = port ? 14 : 3;
        {
            SerialSRXL2 driver(&firstTx, &firstRx, signal, port);
            input(driver, firstIn, hello400, sizeof(hello400), 1400);
            send(driver, 1600);
            send(driver, 2816);
            nowUs = 3000;
            deliver(driver, true, channels);
            nowUs = 3200;
            deliver(driver, true, channels);
            channels[2] = 1811;
            nowUs = 5000;
            deliver(driver, true, channels);
            send(driver, 23000);
            TEST_ASSERT_EQUAL_HEX8(0x54, uint8_t(firstOut[firstOut.size() - 4]));
            TEST_ASSERT_EQUAL_HEX8(0xD5, uint8_t(firstOut[firstOut.size() - 3]));
            send(driver, 23400);
        }
        nowUs = 30000;
        std::string in, out;
        BinaryStringStream rx(in), tx(out);
        SerialSRXL2 replacement(&tx, &rx, signal, port);
        TEST_ASSERT_EQUAL(115200, uart.baud);
        send(replacement, 50000);
        TEST_ASSERT_TRUE(out.empty()); // Peer is still at 400k; fresh startup has no evidence.
        // Simulate the peer returning to 115200 after 50 ms without the old master.
        input(replacement, in, announce400, sizeof(announce400), 73400);
        send(replacement, 73574);
        TEST_ASSERT_EQUAL(14, out.size());
        TEST_ASSERT_EQUAL_HEX8(0x40, uint8_t(out[4]));
        TEST_ASSERT_EQUAL(115200, uart.baud);
        send(replacement, 74790);
        input(replacement, in, hello400, sizeof(hello400), 74964);
        send(replacement, 75138);
        send(replacement, 76354);
        TEST_ASSERT_EQUAL(400000, uart.baud);
        nowUs = 78000;
        deliver(replacement, true, channels);
        nowUs = 78100;
        deliver(replacement, true, channels);
        send(replacement, 96354);
        assert_neutral(out, 0); // The previous driver's neutral release was not inherited.
        send(replacement, 96754);
        input(replacement, in, esc, sizeof(esc), 96928);
        channels[2] = 992;
        nowUs = 98000;
        deliver(replacement, true, channels);
        channels[2] = 1811;
        nowUs = 100000;
        deliver(replacement, true, channels);
        send(replacement, 116354);
        TEST_ASSERT_EQUAL_HEX8(0x54, uint8_t(out[out.size() - 4]));
        TEST_ASSERT_EQUAL_HEX8(0xD5, uint8_t(out[out.size() - 3]));
    }
}

void test_tx_done_after_clock_snapshot_does_not_reset_healthy_startup()
{
    for (uint8_t port : {0, 1})
    for (bool fast : {false, true})
    for (bool readCallback : {false, true})
    for (uint32_t offset : {0u, 0xFFFFF500u})
    {
        selectSmartPort(port);
        nowUs = offset;
        std::string in, out;
        BinaryStringStream rx(in), tx(out);
        SerialSRXL2 driver(&tx, &rx, port ? 14 : 3, port);
        input(driver, in, fast ? hello400 : hello, sizeof(hello), offset + 1400);
        send(driver, offset + 1600);
        TEST_ASSERT_EQUAL(14, out.size());
        auto &uart = port ? uartStartup1 : uartStartup;
        const unsigned begins = uart.begins;
        const unsigned resets = transportResets[port];
        // TX_DONE can preempt the callback after its initial micros() read.
        txInterruptDelayUs = 1;
        if (readCallback)
        {
            nowUs = offset + 2816;
            driver.processSerialInput();
        }
        else send(driver, offset + 2816);
        txInterruptDelayUs = 0;
        TEST_ASSERT_EQUAL(begins, uart.begins);
        TEST_ASSERT_EQUAL(resets, transportResets[port]);
        TEST_ASSERT_EQUAL_UINT32(fast ? 400000 : 115200, txBaud);
        input(driver, in, esc, sizeof(esc), offset + 3000);
        uint32_t channels[16] = {};
        channels[2] = 992;
        nowUs = offset + 4000;
        deliver(driver, true, channels);
        deliver(driver, true, channels);
        channels[2] = 1811;
        nowUs = offset + 5000;
        deliver(driver, true, channels);
        send(driver, offset + 23000);
        TEST_ASSERT_EQUAL(30, out.size());
        TEST_ASSERT_EQUAL(0, uint8_t(out[out.size() - 13]));
        TEST_ASSERT_EQUAL_HEX8(0x54, uint8_t(out[out.size() - 4]));
        TEST_ASSERT_EQUAL_HEX8(0xD5, uint8_t(out[out.size() - 3]));
        send(driver, offset + 24400);
    }
}

void test_stalled_transmit_recovers_on_either_port_and_requires_neutral()
{
    for (uint8_t port : {0, 1})
    {
        selectSmartPort(port);
        std::string in, out;
        BinaryStringStream rx(in), tx(out);
        SerialSRXL2 driver(&tx, &rx, port ? 14 : 3, port);
        establish(driver, in, out);
        auto &uart = port ? uartStartup1 : uartStartup;
        auto &other = port ? uartStartup : uartStartup1;
        const unsigned begins = uart.begins;
        const unsigned otherBegins = other.begins;
        const unsigned resets = transportResets[port];
        const unsigned otherResets = transportResets[1 - port];
        uint32_t channels[16] = {};
        channels[2] = 1811;
        nowUs = 60000;
        deliver(driver, true, channels);
        autoTxDone = false;
        send(driver, 73000);
        const size_t sent = out.size();
        TEST_ASSERT_TRUE(busDriving);
        send(driver, 92999);
        TEST_ASSERT_TRUE(busDriving);
        send(driver, 93000);
        TEST_ASSERT_FALSE(busDriving);
        TEST_ASSERT_EQUAL(sent, out.size());
        in.append("stale RX bytes");
        send(driver, 142999);
        TEST_ASSERT_EQUAL(begins, uart.begins);
        nowUs = 143000;
        driver.sendQueuedData(0);
        TEST_ASSERT_EQUAL(begins + 1, uart.begins);
        TEST_ASSERT_EQUAL(otherBegins, other.begins);
        TEST_ASSERT_EQUAL(resets + 1, transportResets[port]);
        TEST_ASSERT_EQUAL(otherResets, transportResets[1 - port]);
        TEST_ASSERT_EQUAL(0, rx.available());
        autoTxDone = true;
        input(driver, in, hello, sizeof(hello), 143200);
        send(driver, 143374);
        send(driver, 144590);
        nowUs = 145000;
        deliver(driver, true, channels);
        send(driver, 164590);
        assert_neutral(out, 0);
        send(driver, 165980);
        input(driver, in, esc, sizeof(esc), 166180);
        channels[2] = 992;
        nowUs = 167000;
        deliver(driver, true, channels);
        channels[2] = 1811;
        nowUs = 168000;
        deliver(driver, true, channels);
        send(driver, 184590);
        TEST_ASSERT_EQUAL_HEX8(0x54, uint8_t(out[out.size() - 4]));
        TEST_ASSERT_EQUAL_HEX8(0xD5, uint8_t(out[out.size() - 3]));
        send(driver, 185980);
    }
}

void test_failed_uart_restart_is_retried_without_driving_the_bus()
{
    std::string in, out;
    BinaryStringStream rx(in), tx(out);
    SerialSRXL2 driver(&tx, &rx, 3);
    establish(driver, in, out);
    autoTxDone = false;
    send(driver, 73000);
    send(driver, 93000);
    TEST_ASSERT_FALSE(busDriving);
    uartStartup.beginSucceeds = false;
    send(driver, 143000);
    const unsigned begins = uartStartup.begins;
    const size_t sent = out.size();
    uartStartup.beginSucceeds = true;
    send(driver, 2142999);
    TEST_ASSERT_EQUAL(begins, uartStartup.begins);
    TEST_ASSERT_EQUAL(sent, out.size());
    TEST_ASSERT_FALSE(busDriving);
    in.append(reinterpret_cast<const char *>(hello), sizeof(hello));
    nowUs = 2143000;
    driver.processSerialInput(); // This batch predates the same-baud UART restart.
    TEST_ASSERT_EQUAL(begins + 1, uartStartup.begins);
    TEST_ASSERT_FALSE(busDriving);
    autoTxDone = true;
    send(driver, 2143174);
    TEST_ASSERT_EQUAL_HEX8(0x40, uint8_t(out[out.size() - 10]));
    TEST_ASSERT_TRUE(busDriving);
    send(driver, 2144390);
    input(driver, in, hello, sizeof(hello), 2144590);
    send(driver, 2144764);
    send(driver, 2145980);
}

void test_transmit_watchdog_and_uart_restart_survive_clock_wrap()
{
    const uint32_t offset = 0xFFFF7000u;
    for (uint8_t port : {0, 1})
    {
        selectSmartPort(port);
        autoTxDone = true;
        nowUs = offset;
        std::string in, out;
        BinaryStringStream rx(in), tx(out);
        SerialSRXL2 driver(&tx, &rx, port ? 14 : 3, port);
        input(driver, in, hello, sizeof(hello), offset + 1400);
        send(driver, offset + 1600);
        send(driver, offset + 2816);
        autoTxDone = false;
        send(driver, offset + 23000);
        TEST_ASSERT_TRUE(busDriving);
        send(driver, offset + 42999);
        TEST_ASSERT_TRUE(busDriving);
        send(driver, offset + 43000);
        TEST_ASSERT_FALSE(busDriving);
        auto &uart = port ? uartStartup1 : uartStartup;
        const unsigned begins = uart.begins;
        send(driver, offset + 92999);
        TEST_ASSERT_EQUAL(begins, uart.begins);
        nowUs = offset + 93000;
        driver.sendQueuedData(0);
        TEST_ASSERT_EQUAL(begins + 1, uart.begins);
        TEST_ASSERT_FALSE(busDriving);
        autoTxDone = true;
    }
}

void test_recovery_does_not_drive_an_externally_busy_bus()
{
    for (uint8_t port : {0, 1})
    {
        selectSmartPort(port);
        autoTxDone = true;
        std::string in, out;
        BinaryStringStream rx(in), tx(out);
        SerialSRXL2 driver(&tx, &rx, port ? 14 : 3, port);
        establish(driver, in, out);
        send(driver, 73000);
        send(driver, 74400);
        uint32_t channels[16] = {};
        channels[2] = 992;
        for (uint32_t now = 103000; now < 2073000; now += 50000)
        {
            nowUs = now;
            deliver(driver, true, channels);
        }
        auto &uart = port ? uartStartup1 : uartStartup;
        const unsigned begins = uart.begins;
        auto &busy = port ? secondaryReceiving : uartReceiving;
        busy = true;
        const size_t sent = out.size();
        send(driver, 2073000);
        TEST_ASSERT_EQUAL(begins + 1, uart.begins);
        send(driver, 2073200);
        TEST_ASSERT_EQUAL(sent, out.size());
        TEST_ASSERT_FALSE(busDriving);
        busy = false;
        send(driver, 2073400);
        TEST_ASSERT_EQUAL(sent + 14, out.size());
        TEST_ASSERT_EQUAL_HEX8(0x21, uint8_t(out[sent + 1]));
        send(driver, 2074616);
    }
}

void run_adapter_tests()
{
    RUN_TEST(test_tx_done_after_clock_snapshot_does_not_reset_healthy_startup);
    RUN_TEST(test_stalled_transmit_recovers_on_either_port_and_requires_neutral);
    RUN_TEST(test_failed_uart_restart_is_retried_without_driving_the_bus);
    RUN_TEST(test_transmit_watchdog_and_uart_restart_survive_clock_wrap);
    RUN_TEST(test_recovery_does_not_drive_an_externally_busy_bus);
    RUN_TEST(test_master_recreation_starts_slow_and_requires_new_neutral);
    RUN_TEST(test_fast_adapter_changes_rate_after_final_stop_bit_on_either_port);
    RUN_TEST(test_default_adapter_does_not_change_rate_or_flush_immediate_reply);
    RUN_TEST(test_early_fast_capability_survives_handoff_without_duplicate_reply);
    RUN_TEST(test_fast_adapter_preserves_link_through_inhibition_and_rearms_safely);
    RUN_TEST(test_buffered_fast_reply_is_consumed_before_health_timeout);

    UnitySetTestFile(__FILE__);
    RUN_TEST(test_smart_startup_attaches_receive_without_driving_the_signal_pin);
    RUN_TEST(test_early_startup_ack_handles_a_fresh_announcement_and_releases_the_wire);
    RUN_TEST(test_early_startup_does_not_ack_corrupt_or_nonannouncement_frames);
    RUN_TEST(test_early_startup_acknowledges_buffered_announcements_after_hardware_idle);
    RUN_TEST(test_early_startup_recovers_after_unsuitable_input_before_an_announcement);
    RUN_TEST(test_normal_driver_finishes_acknowledged_startup_without_an_addressed_reply);
    RUN_TEST(test_aircraft_requires_fresh_low_ch3_on_both_ports);
    RUN_TEST(test_adapter_ch3_and_all_inhibition_paths);
    RUN_TEST(test_adapter_missing_frames_do_not_refresh_cached_throttle);
    RUN_TEST(test_adapter_missed_flag_sends_fade_until_sample_expires);
    RUN_TEST(test_missing_raw_ch3_is_not_an_extreme_throttle_snapshot);
    RUN_TEST(test_adapter_real_crsf_payload_and_budget);
    RUN_TEST(test_esc_sensors_reach_the_real_elrs_downlink_queue);
    RUN_TEST(test_adapter_voltage_fallback_and_sentinel_suppression);
    RUN_TEST(test_voltage_fallback_and_receiver_voltage_keep_separate_queue_entries);
    RUN_TEST(test_other_battery_detection_survives_srxl2_startup_expiry_and_removal);
    RUN_TEST(test_rf_resync_drops_stale_callback_without_changing_core_latches);
    RUN_TEST(test_late_receive_hardware_and_partial_reply_block_transmit);
    RUN_TEST(test_first_pending_neutral_after_rf_reset_cannot_release_motion);
    RUN_TEST(test_live_driver_revokes_motion_when_another_protocol_is_selected);
    RUN_TEST(test_tx_interrupt_releases_bus_while_main_loop_is_suspended);
    RUN_TEST(test_split_echo_and_buffered_reply_survive_delayed_tx_done_callback);
    RUN_TEST(test_adapter_preserves_delayed_genuine_reply_after_complete_echo);
    RUN_TEST(test_secondary_uses_its_uart_and_ignores_primary_receive_activity);
    RUN_TEST(test_secondary_preserves_neutral_and_all_inhibition_paths);
    RUN_TEST(test_secondary_startup_fifo_prefix_and_handoff_match_port_and_pin);
    RUN_TEST(test_secondary_startup_rejects_a_corrupt_fifo_prefix);
    RUN_TEST(test_airport_masks_only_the_primary_control_permission);
    RUN_TEST(test_srxl2_input_passes_only_bytes_returned_by_the_stream);
    RUN_TEST(test_rejected_owner_leaves_uart_irq_input_and_telemetry_with_first_owner);
    RUN_TEST(test_failed_irq_allocation_is_inert_and_releases_its_receive_uart);
    RUN_TEST(test_failed_receive_startup_is_inert_and_preserves_handoff_for_replacement);
}
