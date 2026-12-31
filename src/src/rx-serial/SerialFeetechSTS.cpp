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

#define STS_REG_TORQUE_ENABLE   0x28 // Register 40: Torque Enable (1 byte: 1 = ON, 0 = OFF)
#define STS_REG_GOAL_POS        0x2A // Register 42: Goal Position (2 bytes, 0..4095)

#define STS_MAX_SERVOS          16
#define STS_TORQUE_REFRESH_MS   500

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
#if !defined(PLATFORM_ESP32) || defined(TARGET_NATIVE)
    (void)halfDuplexPin;
    (void)uartNum;
#endif
    setRXMode();
}

void SerialFeetechSTS::setTXMode() const
{
#if defined(PLATFORM_ESP32) && !defined(TARGET_NATIVE)
    halfDuplex.setTX();
#endif
}

void SerialFeetechSTS::setRXMode() const
{
#if defined(PLATFORM_ESP32) && !defined(TARGET_NATIVE)
    halfDuplex.setRX();
#endif
}

bool SerialFeetechSTS::isTxComplete() const
{
    if ((int32_t)(micros() - txCompleteDeadlineUs) < 0)
    {
        return false;
    }
#if defined(PLATFORM_ESP32) && !defined(TARGET_NATIVE)
    return halfDuplex.isTxIdle();
#else
    return true;
#endif
}

void SerialFeetechSTS::transmitPacket(const uint8_t *pkt, uint8_t len, uint32_t marginUs)
{
    setTXMode();
    _outputPort->write(pkt, len);
    // 10 us per byte at 1,000,000 bps (8N1) + safety margin
    txCompleteDeadlineUs = micros() + (len * 10U) + marginUs;
    busState = STS_SENDING;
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

void SerialFeetechSTS::sendTorqueCommand(bool enable)
{
    uint8_t tqPkt[8] = {
        STS_HEADER,
        STS_HEADER,
        STS_BROADCAST_ID,
        0x04,                  // Length
        STS_INST_WRITE,        // 0x03
        STS_REG_TORQUE_ENABLE, // 0x28
        (uint8_t)(enable ? 0x01 : 0x00),
        0x00
    };
    tqPkt[7] = calcChecksum(&tqPkt[2], 5);
    transmitPacket(tqPkt, sizeof(tqPkt), 30U);
}

uint32_t SerialFeetechSTS::sendRCFrame(bool frameAvailable, bool frameMissed, uint32_t *channelData)
{
    (void)frameMissed;

    if (busState == STS_SENDING)
    {
        if (!isTxComplete())
        {
            return DURATION_IMMEDIATELY;
        }
        setRXMode();
        busState = STS_IDLE;
    }

    const uint32_t now = millis();

    if (connectionState == disconnected)
    {
        const eFailsafeMode fsMode = config.GetFailsafeMode();
        if (fsMode == FAILSAFE_NO_PULSES)
        {
            if (!hasSentTorque || lastTorqueEnabled || (now - lastTorqueRefreshMs) >= STS_TORQUE_REFRESH_MS)
            {
                hasSentTorque = true;
                lastTorqueEnabled = false;
                lastTorqueRefreshMs = now;
                sendTorqueCommand(false);
            }
            return DURATION_IMMEDIATELY;
        }
        // FAILSAFE_LAST_POSITION (and unsupported FAILSAFE_SET): stop transmitting so servos hold last position
        return DURATION_IMMEDIATELY;
    }

    if (!frameAvailable || !channelData)
    {
        return DURATION_IMMEDIATELY;
    }

    // Periodically refresh broadcast Torque Enable (Reg 0x28 = 1) so servos powered after boot still engage
    if (!hasSentTorque || !lastTorqueEnabled || (now - lastTorqueRefreshMs) >= STS_TORQUE_REFRESH_MS)
    {
        hasSentTorque = true;
        lastTorqueEnabled = true;
        lastTorqueRefreshMs = now;
        sendTorqueCommand(true);
        return DURATION_IMMEDIATELY;
    }

    // SYNC_WRITE (0x83) for IDs 1..servoCount -> Goal Position (Reg 0x2A, 2 bytes each)
    // Broadcast instruction produces no status reply, avoiding bus contention on single-wire / ESP8266 TX
    const uint8_t servoCount = constrain(config.GetStsServoCount(), 1, STS_MAX_SERVOS);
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

    transmitPacket(pkt, idx + 1, 80U);
    return DURATION_IMMEDIATELY;
}

void SerialFeetechSTS::sendQueuedData(uint32_t maxBytesToSend)
{
    (void)maxBytesToSend;

    if (busState == STS_SENDING && isTxComplete())
    {
        setRXMode();
        busState = STS_IDLE;
    }
}
