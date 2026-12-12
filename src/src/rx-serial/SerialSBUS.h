#pragma once

#include "SerialIO.h"

class SerialSBUS final : public SerialIO {
public:
    // djiRsPro: send the channels scaled and mapped for the DJI RS Pro gimbal
    explicit SerialSBUS(Stream &out, Stream &in, bool djiRsPro = false) : SerialIO(&out, &in), djiRsPro(djiRsPro) {}
    ~SerialSBUS() override = default;

    uint32_t sendRCFrame(bool frameAvailable, bool frameMissed, uint32_t *channelData) override;

private:
    void processBytes(uint8_t *bytes, uint16_t size) override {};

    const bool djiRsPro;
};
