#pragma once

#include <cstddef>
#include <cstdint>

#include "crsf_protocol.h"

namespace USBJoystick
{
constexpr uint8_t AXIS_COUNT = 8;
constexpr uint8_t MAX_BUTTON_COUNT = 32;
constexpr uint8_t CHANNEL_COUNT = 16;
constexpr uint8_t MAX_REPORT_LENGTH = 20;
constexpr int16_t AXIS_MIN = -32768;
constexpr int16_t AXIS_MAX = 32767;
constexpr uint16_t MAPPING_UNUSED_MASK = 0xFE00;

typedef struct
{
    uint8_t axisCount;
    uint8_t buttonCount;
    uint8_t reportLength;
    uint8_t axisUsage[AXIS_COUNT];
    uint8_t axisChannel[AXIS_COUNT];
    bool axisInverted[AXIS_COUNT];
    uint8_t buttonChannel[MAX_BUTTON_COUNT];
    uint8_t buttonPosition[MAX_BUTTON_COUNT];
    uint8_t buttonPositions[MAX_BUTTON_COUNT];
} layout_t;

int16_t mapAxis(uint32_t value);
bool buildLayout(const uint16_t mappings[CHANNEL_COUNT], layout_t &layout);
bool validateMappings(const uint16_t mappings[CHANNEL_COUNT]);
bool mapChannels(const uint32_t channels[CHANNEL_COUNT], const layout_t &layout,
                 uint8_t *report, size_t reportLength);
}
