#pragma once

#include "SerialIO.h"
#include "device.h"

#if defined(TARGET_RX) || defined(UNIT_TEST)

// Shared base for receive-only ESC telemetry bridges.
// Derived classes parse their own frames into `decoded` and call scheduleTelemetry();
// the base translates the decoded values to standard CRSF telemetry frames.
// The base never clears the has* flags. Derived classes own them and set or clear
// each one on every frame, as some protocols do not carry every value in every frame.
class SerialEscTelemetry : public SerialIO
{
public:
    uint32_t sendRCFrame(bool frameAvailable, bool frameMissed, uint32_t *channelData) override { return DURATION_IMMEDIATELY; }

protected:
    explicit SerialEscTelemetry(Stream *output, Stream *input) : SerialIO(output, input) {}

    struct DecodedData
    {
        uint32_t rpm = 0;                   // revolutions per minute
        uint16_t voltageDeciVolts = 0;      // 0.1 volt
        uint16_t currentDeciAmps = 0;       // 0.1 ampere
        uint16_t consumedMah = 0;           // milliampere-hour
        int16_t temperatureDeciCelsius = 0; // 0.1 degree Celsius
        uint16_t becMillivolts = 0;         // millivolt
        bool hasRpm = false;                // rpm is valid
        bool hasVoltage = false;            // voltage is valid
        bool hasCurrent = false;            // current is valid
        bool hasConsumedMah = false;        // consumed capacity is valid
        bool hasTemperature = false;        // temperature is valid
        bool hasBecVoltage = false;         // BEC voltage is valid
    };

    void scheduleTelemetry();

    void sendCRSFbattery();
    void sendCRSFrpm();
    void sendCRSFtemp();
    void sendCRSFbecVoltage();

    static uint16_t readU16LE(const uint8_t *data);
    static uint32_t toBigEndian24(uint32_t value);

    uint32_t validFrameCount = 0;

    DecodedData decoded;

private:
    bool sendTemperatureNext = true;
};

#endif
