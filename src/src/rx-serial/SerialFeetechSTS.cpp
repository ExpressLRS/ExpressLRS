#include "SerialFeetechSTS.h"
#if !defined(TARGET_NATIVE)
#include "config.h"
#endif
#include "crsf_protocol.h"
#include "common.h"
#include "helpers.h"

// Feetech STS / Waveshare ST Protocol Constants (1,000,000 bps)
#define STS_HEADER              0xFF
#define STS_BROADCAST_ID        0xFE
#define STS_INST_WRITE          0x03
#define STS_INST_SYNC_WRITE     0x83

#define STS_REG_TORQUE_ENABLE   0x28 // Register 40: Torque Enable (1 byte: 1 = ON)
#define STS_REG_GOAL_POS        0x2A // Register 42: Goal Position (2 bytes, 0..4095)

#define STS_MAX_SERVOS          16

// For full 360-deg travel, use 0..4095 (center 2048).
// The following values are for a typical 90-deg travel (with +547 offset around 1500us).
#define STS_POS_MIN             1536
#define STS_POS_MAX             2560

SerialFeetechSTS::SerialFeetechSTS(Stream &out, Stream &in, const int8_t halfDuplexPin, const uint8_t uartNum)
    : SerialIO(&out, &in)
#if defined(PLATFORM_ESP32) && !defined(TARGET_NATIVE)
    , halfDuplex(halfDuplexPin, uartNum)
#endif
{
#if !defined(PLATFORM_ESP32)
    (void)halfDuplexPin;
    (void)uartNum;
#endif
    setRXMode();
}

void SerialFeetechSTS::setTXMode() const
{
#if defined(PLATFORM_ESP32)
    halfDuplex.setTX();
#endif
}

void SerialFeetechSTS::setRXMode() const
{
#if defined(PLATFORM_ESP32)
    halfDuplex.setRX();
#endif
}

uint8_t SerialFeetechSTS::calcChecksum(const uint8_t *buf, uint8_t len)
{
    uint8_t sum = 0;
    for (uint8_t i = 0; i < len; i++)
    {
        sum += buf[i];
    }
    return ~sum;
}

uint32_t SerialFeetechSTS::sendRCFrame(bool frameAvailable, bool frameMissed, uint32_t *channelData)
{
    (void)frameMissed;
    if (!frameAvailable || !channelData)
    {
        return DURATION_IMMEDIATELY;
    }

    // Prevent overlapping TX packets
    if (busState != STS_IDLE)
    {
        return DURATION_IMMEDIATELY;
    }

    // One-time broadcast Torque Enable (Reg 0x28 = 1) once servo MCU has booted (>150ms)
    if (!torqueEnabledSent && millis() > 150)
    {
        torqueEnabledSent = true;
        uint8_t tqPkt[8] = {
            STS_HEADER,
            STS_HEADER,
            STS_BROADCAST_ID,
            0x04,                  // Length
            STS_INST_WRITE,        // 0x03
            STS_REG_TORQUE_ENABLE, // 0x28
            0x01,                  // Enable = 1
            0x00
        };
        tqPkt[7] = calcChecksum(&tqPkt[2], 5);

        setTXMode();
        _outputPort->write(tqPkt, sizeof(tqPkt));
        txCompleteDeadlineUs = micros() + 110;
        busState = STS_SENDING_SYNC_WRITE;
        return DURATION_IMMEDIATELY;
    }

    const uint8_t servoCount = constrain(config.GetStsServoCount(), 1, STS_MAX_SERVOS);

    if (servoCount == 1)
    {
        // Fast single-servo WRITE_DATA (0x03) to ID 1 -> Goal Position (Reg 0x2A, 2 bytes)
        // Packet: [FF, FF, ID(01), LEN(05), INST(03), REG(2A), PosL, PosH, CHK] = 9 bytes
        uint16_t pos = fmap(constrain(channelData[0], CRSF_CHANNEL_VALUE_1000, CRSF_CHANNEL_VALUE_2000),
                            CRSF_CHANNEL_VALUE_1000, CRSF_CHANNEL_VALUE_2000, STS_POS_MIN, STS_POS_MAX);

        uint8_t pkt[9] = {
            STS_HEADER,
            STS_HEADER,
            0x01,                          // Servo ID 1
            0x05,                          // Length: Instruction + Reg + 2 Data + Checksum
            STS_INST_WRITE,                // 0x03
            STS_REG_GOAL_POS,              // 0x2A
            (uint8_t)(pos & 0xFF),         // Low byte
            (uint8_t)((pos >> 8) & 0xFF),  // High byte
            0x00
        };
        pkt[8] = calcChecksum(&pkt[2], 6);

        setTXMode();
        _outputPort->write(pkt, sizeof(pkt));

        // 9 bytes at 1,000,000 bps takes 90 us; add 30 us margin
        txCompleteDeadlineUs = micros() + 120;
        busState = STS_SENDING_SYNC_WRITE;
    }
    else
    {
        // Multi-servo SYNC_WRITE (0x83) for IDs 1..servoCount -> Goal Position (Reg 0x2A, 2 bytes each)
        // Total size: 7 header/param bytes + (servoCount * 3) servo bytes + 1 checksum
        constexpr uint8_t dataLenPerServo = 2;
        const uint8_t paramLen = 2 + servoCount * (1 + dataLenPerServo);
        uint8_t pkt[8 + STS_MAX_SERVOS * 3];

        pkt[0] = STS_HEADER;
        pkt[1] = STS_HEADER;
        pkt[2] = STS_BROADCAST_ID;
        pkt[3] = paramLen + 2; // Instruction + Params + Checksum
        pkt[4] = STS_INST_SYNC_WRITE;
        pkt[5] = STS_REG_GOAL_POS;
        pkt[6] = dataLenPerServo;

        uint8_t idx = 7;
        for (uint8_t i = 0; i < servoCount; i++)
        {
            uint16_t pos = fmap(constrain(channelData[i], CRSF_CHANNEL_VALUE_1000, CRSF_CHANNEL_VALUE_2000),
                                CRSF_CHANNEL_VALUE_1000, CRSF_CHANNEL_VALUE_2000, STS_POS_MIN, STS_POS_MAX);
            pkt[idx++] = i + 1;              // Servo ID 1..servoCount
            pkt[idx++] = pos & 0xFF;         // Low byte
            pkt[idx++] = (pos >> 8) & 0xFF;  // High byte
        }
        pkt[idx] = calcChecksum(&pkt[2], idx - 2);

        const uint8_t totalBytes = idx + 1;
        setTXMode();
        _outputPort->write(pkt, totalBytes);

        // 10 us per byte at 1,000,000 bps + 80 us margin
        txCompleteDeadlineUs = micros() + (totalBytes * 10U) + 80U;
        busState = STS_SENDING_SYNC_WRITE;
    }

    return DURATION_IMMEDIATELY;
}

void SerialFeetechSTS::sendQueuedData(uint32_t maxBytesToSend)
{
    (void)maxBytesToSend;

    if (busState == STS_SENDING_SYNC_WRITE)
    {
#if defined(PLATFORM_ESP32) && !defined(TARGET_NATIVE)
        if ((int32_t)(micros() - txCompleteDeadlineUs) >= 0 && halfDuplex.isTxIdle())
#else
        if ((int32_t)(micros() - txCompleteDeadlineUs) >= 0)
#endif
        {
            setRXMode();
            busState = STS_IDLE;
        }
    }
}
