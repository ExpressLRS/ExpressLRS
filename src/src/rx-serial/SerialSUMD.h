#pragma once

#include "SerialIO.h"
#include "crc.h"

class SerialSUMD final : public SerialIO {
public:
    explicit SerialSUMD(Stream &out, Stream &in) : SerialIO(&out, &in) { crc2Byte.init(16, 0x1021); }
    ~SerialSUMD() override = default;

    uint32_t sendRCFrame(bool frameAvailable, bool frameMissed, uint32_t *channelData) override;

private:
    Crc2Byte crc2Byte {};
    bool linkSeen = false; // nothing is sent until the first link, as there is no position to hold
    void processBytes(uint8_t *bytes, uint16_t size) override {};
};
