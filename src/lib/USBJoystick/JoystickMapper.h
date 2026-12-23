#pragma once

#include <cstddef>
#include <cstdint>

#include "crsf_protocol.h"

namespace USBJoystick
{
constexpr uint8_t AXIS_COUNT = 8;
constexpr uint8_t MAX_BUTTON_COUNT = 128;
constexpr uint8_t CHANNEL_COUNT = 16;
constexpr uint8_t MAX_REPORT_LENGTH = AXIS_COUNT * 2 + (MAX_BUTTON_COUNT + 7) / 8;
constexpr uint8_t NO_CHANNEL = 0xff;
constexpr int16_t AXIS_MIN = -32768;
constexpr int16_t AXIS_MAX = 32767;
constexpr uint32_t DEFAULT_REPORT_CHANGE_THRESHOLD = 2;

typedef struct
{
    uint8_t axisCount;
    uint8_t buttonCount;
    uint8_t reportLength;
    uint8_t axisChannel[AXIS_COUNT];
    uint8_t invertedAxes;
    uint8_t buttonBase[CHANNEL_COUNT];
    uint8_t buttonPositions[CHANNEL_COUNT];
} layout_t;

int16_t mapAxis(uint32_t value);
bool buildLayout(const uint16_t mappings[CHANNEL_COUNT], layout_t &layout);
bool validateMappings(const uint16_t mappings[CHANNEL_COUNT]);
// Suppresses HID reports caused by small noisy channel movements.
bool channelsChanged(const uint32_t channels[CHANNEL_COUNT],
                     const uint32_t previous[CHANNEL_COUNT], const layout_t &layout,
                     uint32_t threshold = DEFAULT_REPORT_CHANGE_THRESHOLD);
bool mapChannels(const uint32_t channels[CHANNEL_COUNT], const layout_t &layout,
                 uint8_t *report, size_t reportLength);
}
