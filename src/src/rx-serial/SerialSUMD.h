#pragma once

#include "SerialIO.h"
#include "common.h"
#include "crc.h"

class SerialSUMD final : public SerialIO {
public:
    explicit SerialSUMD(Stream &out, Stream &in) : SerialIO(&out, &in) { crc2Byte.init(16, 0x1021); }
    ~SerialSUMD() override = default;

    uint32_t sendRCFrame(bool frameAvailable, bool frameMissed, uint32_t *channelData) override;

private:
    Crc2Byte crc2Byte {};
    // The channels last sent while not failsafed. ChannelData can't be held in failsafe, as it is
    // reset by a re-sync and still follows the sticks on a model or teamrace mismatch
    uint32_t heldChannels[CRSF_NUM_CHANNELS] {};
    bool hasHeldChannels = false;
    void processBytes(uint8_t *bytes, uint16_t size) override {};
};
