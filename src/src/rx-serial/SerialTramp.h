#pragma once

#include "SerialIO.h"
#include "CRSFRouter.h"
#include "HalfDuplex.h"
#include "device.h"

class SerialTramp final : public SerialIO, public CRSFConnector {
public:
    // halfDuplexPin: the TX pin of UART uartNum, used for both directions
    SerialTramp(Stream &out, Stream &in, int8_t halfDuplexPin, uint8_t uartNum);
    ~SerialTramp() override;

    void sendQueuedData(uint32_t maxBytesToSend) override;
    uint32_t sendRCFrame(bool frameAvailable, bool frameMissed, uint32_t *channelData) override { return DURATION_IMMEDIATELY; }

    void forwardMessage(const crsf_header_t *message) override;
private:
    void processBytes(uint8_t *bytes, uint16_t size) override {};
#if defined(PLATFORM_ESP32)
    HalfDuplex halfDuplex;
#endif
};
