#include "SerialScorpion_TLM.h"

#if defined(TARGET_RX) || defined(UNIT_TEST)

#include "common.h"

#include <cstring>

namespace
{
// Scorpion telemetry is an unsolicited 22-byte, little-endian frame at 38400 8N1.
// Only fields consumed by this driver are listed below:
//   0       packet type (0x55)
//   2       frame length (22)
//   4..6    timestamp (ms)
//   7       throttle (0.5%)
//   8..9    current (0.1A)
//   10..11  pack voltage (0.1V)
//   12..13  consumed capacity (mAh)
//   14      ESC temperature (1 degree C)
//   15      PWM (0.5%)
//   16      BEC voltage (0.1V)
//   17..18  RPM divided by 5
//   19      status
//   20..21  CRC16, least-significant byte first
constexpr uint8_t TIMESTAMP_OFFSET = 4;
constexpr uint8_t THROTTLE_OFFSET = 7;
constexpr uint8_t CURRENT_OFFSET = 8;
constexpr uint8_t VOLTAGE_OFFSET = 10;
constexpr uint8_t CAPACITY_OFFSET = 12;
constexpr uint8_t TEMPERATURE_OFFSET = 14;
constexpr uint8_t PWM_OFFSET = 15;
constexpr uint8_t BEC_VOLTAGE_OFFSET = 16;
constexpr uint8_t RPM_OFFSET = 17;
constexpr uint8_t STATUS_OFFSET = 19;

constexpr uint16_t THROTTLE_SCALE = 5;
constexpr uint16_t TEMPERATURE_SCALE = 10;
constexpr uint16_t PWM_SCALE = 5;
constexpr uint16_t BEC_VOLTAGE_SCALE = 100;
constexpr uint16_t RPM_SCALE = 5;

constexpr uint16_t CRC_POLYNOMIAL = 0x8408;
}

void SerialScorpion_TLM::processBytes(uint8_t *bytes, uint16_t size)
{
    const uint32_t now = millis();
    if (framePosition != 0 && partialFrameTimedOut(now, lastReceivedByteMs))
    {
        resetParser();
    }

    if (size != 0)
    {
        lastReceivedByteMs = now;
    }

    for (uint16_t i = 0; i < size; ++i)
    {
        processByte(bytes[i]);
    }
}

void SerialScorpion_TLM::resetParser()
{
    framePosition = 0;
}

void SerialScorpion_TLM::resynchronizeParser()
{
    // Retain the longest suffix that may be the start of the next frame.
    while (framePosition != 0)
    {
        uint8_t syncPosition = 1;
        while (syncPosition < framePosition && frame[syncPosition] != PACKET_TYPE)
        {
            ++syncPosition;
        }

        if (syncPosition == framePosition)
        {
            resetParser();
            return;
        }

        framePosition -= syncPosition;
        std::memmove(frame, frame + syncPosition, framePosition);

        if (framePosition <= LENGTH_OFFSET || frame[LENGTH_OFFSET] == FRAME_LENGTH)
        {
            return;
        }
    }
}

void SerialScorpion_TLM::processByte(uint8_t value)
{
    if (framePosition == 0)
    {
        if (value != PACKET_TYPE)
        {
            return;
        }

        frame[framePosition++] = value;
        return;
    }

    frame[framePosition++] = value;

    if (framePosition == LENGTH_OFFSET + 1 && frame[LENGTH_OFFSET] != FRAME_LENGTH)
    {
        resynchronizeParser();
        return;
    }

    if (framePosition != FRAME_LENGTH)
    {
        return;
    }

    if (validateFrame())
    {
        decodeFrame();
        scheduleTelemetry();
        resetParser();
    }
    else
    {
        resynchronizeParser();
    }
}

bool SerialScorpion_TLM::validateFrame() const
{
    if (frame[0] != PACKET_TYPE || frame[LENGTH_OFFSET] != FRAME_LENGTH)
    {
        return false;
    }

    const uint16_t receivedCrc = readU16LE(frame + CRC_OFFSET);
    return calculateCrc(frame, CRC_OFFSET) == receivedCrc;
}

void SerialScorpion_TLM::decodeFrame()
{
    extra.timestampMs = readU24LE(frame + TIMESTAMP_OFFSET);
    extra.throttlePermille = static_cast<uint16_t>(frame[THROTTLE_OFFSET]) * THROTTLE_SCALE;
    decoded.currentDeciAmps = readU16LE(frame + CURRENT_OFFSET);
    decoded.voltageDeciVolts = readU16LE(frame + VOLTAGE_OFFSET);
    decoded.consumedMah = readU16LE(frame + CAPACITY_OFFSET);
    decoded.temperatureDeciCelsius = static_cast<int16_t>(frame[TEMPERATURE_OFFSET] * TEMPERATURE_SCALE);
    extra.pwmPermille = static_cast<uint16_t>(frame[PWM_OFFSET]) * PWM_SCALE;
    decoded.becMillivolts = static_cast<uint16_t>(frame[BEC_VOLTAGE_OFFSET]) * BEC_VOLTAGE_SCALE;
    decoded.rpm = static_cast<uint32_t>(readU16LE(frame + RPM_OFFSET)) * RPM_SCALE;
    extra.status = frame[STATUS_OFFSET];

    decoded.hasRpm = true;
    decoded.hasVoltage = true;
    decoded.hasCurrent = true;
    decoded.hasConsumedMah = true;
    decoded.hasTemperature = true;
    decoded.hasBecVoltage = true;
}

uint32_t SerialScorpion_TLM::readU24LE(const uint8_t *data)
{
    return static_cast<uint32_t>(data[0]) |
        static_cast<uint32_t>(data[1]) << 8U |
        static_cast<uint32_t>(data[2]) << 16U;
}

uint16_t SerialScorpion_TLM::calculateCrc(const uint8_t *data, size_t length)
{
    // Crc2Byte is MSB-first, while Scorpion uses an LSB-first reflected CRC.
    // Keeping this local avoids input/output bit reversal and shared helper changes.
    uint16_t crc = 0;

    while (length-- != 0)
    {
        crc ^= *data++;

        for (uint8_t bit = 0; bit < 8; ++bit)
        {
            crc = (crc & 1U) != 0
                ? static_cast<uint16_t>((crc >> 1U) ^ CRC_POLYNOMIAL)
                : static_cast<uint16_t>(crc >> 1U);
        }
    }

    return crc;
}

bool SerialScorpion_TLM::partialFrameTimedOut(uint32_t now, uint32_t lastReceived)
{
    return static_cast<uint32_t>(now - lastReceived) >= PARTIAL_FRAME_TIMEOUT_MS;
}

#endif
