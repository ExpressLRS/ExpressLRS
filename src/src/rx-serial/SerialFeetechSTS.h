#pragma once

#include "SerialIO.h"
#if defined(PLATFORM_ESP32) && !defined(TARGET_NATIVE)
#include "HalfDuplex.h"
#endif

class SerialFeetechSTS final : public SerialIO
{
public:
    SerialFeetechSTS(Stream &out, Stream &in, int8_t halfDuplexPin = -1, uint8_t uartNum = 0);
    ~SerialFeetechSTS() override = default;

    uint32_t sendRCFrame(bool frameAvailable, bool frameMissed, uint32_t *channelData) override;
    void sendQueuedData(uint32_t maxBytesToSend) override;

private:
#if defined(PLATFORM_ESP32) && !defined(TARGET_NATIVE)
    HalfDuplex halfDuplex;
#endif
    void setTXMode() const;
    void setRXMode() const;
    bool isTxComplete() const;
    void transmitPacket(const uint8_t *pkt, uint8_t len, uint32_t marginUs);
    void sendTorqueCommand(bool enable);

    void processBytes(uint8_t *bytes, uint16_t size) override { (void)bytes; (void)size; }
    static uint8_t calcChecksum(const uint8_t *buf, uint8_t len);

    enum BusState : uint8_t
    {
        STS_IDLE,
        STS_SENDING
    };

    BusState busState = STS_IDLE;
    uint32_t txCompleteDeadlineUs = 0;
    uint32_t lastTorqueRefreshMs = 0;
    bool hasSentInitialTorque = false;
    bool torqueDisabledInFailsafe = false;
};
