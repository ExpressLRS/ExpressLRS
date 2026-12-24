#pragma once

#include "SerialIO.h"
#include "HalfDuplex.h"
#include "device.h"

class SerialFeetechSTS final : public SerialIO
{
public:
    SerialFeetechSTS(Stream &out, Stream &in, int8_t halfDuplexPin, uint8_t uartNum);
    ~SerialFeetechSTS() override = default;

    uint32_t sendRCFrame(bool frameAvailable, bool frameMissed, uint32_t *channelData) override;
    void sendQueuedData(uint32_t maxBytesToSend) override;

private:
#if defined(PLATFORM_ESP32) && !defined(TARGET_NATIVE)
    HalfDuplex halfDuplex;
#endif
    void setTXMode() const;
    void setRXMode() const;

    void processBytes(uint8_t *bytes, uint16_t size) override { (void)bytes; (void)size; }
    uint8_t calcChecksum(const uint8_t *buf, uint8_t len);

    enum BusState : uint8_t
    {
        STS_IDLE,
        STS_SENDING_SYNC_WRITE
    };

    BusState busState = STS_IDLE;
    uint32_t txCompleteDeadlineUs = 0;
    bool torqueEnabledSent = false;
};
