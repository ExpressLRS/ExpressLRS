#pragma once

#include "SerialEscTelemetry.h"

#include <cstddef>

#if defined(TARGET_RX) || defined(UNIT_TEST)

class SerialScorpionTlmTestAccess;

// Receive-only bridge for unsolicited Scorpion Tribunus telemetry.
// Valid ESC frames are translated to standard CRSF telemetry frames.
class SerialScorpion_TLM final : public SerialEscTelemetry
{
public:
    explicit SerialScorpion_TLM(Stream &outputPort, Stream &inputPort) : SerialEscTelemetry(&outputPort, &inputPort) {}
    ~SerialScorpion_TLM() override = default;

private:
    friend class SerialScorpionTlmTestAccess;

    static constexpr uint8_t PACKET_TYPE = 0x55;
    static constexpr uint8_t FRAME_LENGTH = 22;
    static constexpr uint8_t LENGTH_OFFSET = 2;
    static constexpr uint8_t CRC_OFFSET = 20;
    static constexpr uint32_t PARTIAL_FRAME_TIMEOUT_MS = 50;
    static_assert(CRC_OFFSET + sizeof(uint16_t) == FRAME_LENGTH, "Invalid Scorpion frame layout");

    // Fields that are decoded but not sent as telemetry.
    struct ExtraData
    {
        uint32_t timestampMs = 0;                  // ESC timestamp in milliseconds
        uint16_t throttlePermille = 0;             // 0.1 percent
        uint16_t pwmPermille = 0;                  // 0.1 percent
        uint8_t status = 0;                        // ESC status value
    };

    void processBytes(uint8_t *bytes, uint16_t size) override;
    void resetParser();
    void resynchronizeParser();
    void processByte(uint8_t value);
    bool validateFrame() const;
    void decodeFrame();

    static uint32_t readU24LE(const uint8_t *data);
    static uint16_t calculateCrc(const uint8_t *data, size_t length);
    static bool partialFrameTimedOut(uint32_t now, uint32_t lastReceived);

    uint8_t frame[FRAME_LENGTH] = {};
    uint8_t framePosition = 0;

    uint32_t lastReceivedByteMs = 0;

    ExtraData extra;
};

#endif
