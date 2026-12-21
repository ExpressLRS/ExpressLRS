#include "JoystickMapper.h"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace USBJoystick
{
namespace
{
constexpr uint8_t MAPPING_TYPE_MASK = 0x03;
constexpr uint8_t MAPPING_AXIS_SHIFT = 2;
constexpr uint8_t MAPPING_INVERT_BIT = 5;
constexpr uint8_t MAPPING_POSITIONS_SHIFT = 6;
constexpr uint8_t MAPPING_POSITIONS_MASK = 0x07;
constexpr uint8_t MAPPING_NONE = 0;
constexpr uint8_t MAPPING_AXIS = 1;
constexpr uint8_t MAPPING_BUTTON = 2;

uint32_t constrainChannel(uint32_t value)
{
    return std::min<uint32_t>(
        std::max<uint32_t>(value, CRSF_CHANNEL_VALUE_STD_MIN),
        CRSF_CHANNEL_VALUE_STD_MAX);
}
}

int16_t mapAxis(uint32_t value)
{
    const uint32_t constrained = constrainChannel(value);
    const int64_t span = CRSF_CHANNEL_VALUE_STD_MAX - CRSF_CHANNEL_VALUE_STD_MIN;
    const int64_t outputSpan = static_cast<int64_t>(AXIS_MAX) - AXIS_MIN;
    return static_cast<int16_t>(AXIS_MIN +
        (static_cast<int64_t>(constrained - CRSF_CHANNEL_VALUE_STD_MIN) * outputSpan + span / 2) / span);
}

bool buildLayout(const uint16_t mappings[CHANNEL_COUNT], layout_t &layout)
{
    layout_t candidate {};
    int8_t axisChannels[AXIS_COUNT];
    std::fill(std::begin(axisChannels), std::end(axisChannels), -1);
    uint8_t buttonPositions = 0;

    for (uint8_t channel = 0; channel < CHANNEL_COUNT; channel++)
    {
        const uint16_t raw = mappings[channel];
        const uint8_t type = raw & MAPPING_TYPE_MASK;
        if ((raw & MAPPING_UNUSED_MASK) || type > MAPPING_BUTTON)
        {
            return false;
        }

        if (type == MAPPING_NONE)
        {
            if (raw != 0)
            {
                return false;
            }
            continue;
        }

        if (type == MAPPING_AXIS)
        {
            const uint8_t axis = (raw >> MAPPING_AXIS_SHIFT) & 0x07;
            if (axisChannels[axis] != -1 || (raw >> MAPPING_POSITIONS_SHIFT) != 0)
            {
                return false;
            }
            axisChannels[axis] = channel;
            continue;
        }

        if (((raw >> MAPPING_AXIS_SHIFT) & 0x07) != 0 || (raw & (1U << MAPPING_INVERT_BIT)) != 0)
        {
            return false;
        }
        const uint8_t positions = ((raw >> MAPPING_POSITIONS_SHIFT) & MAPPING_POSITIONS_MASK) + 1;
        if (buttonPositions + positions > MAX_BUTTON_COUNT)
        {
            return false;
        }
        for (uint8_t position = 0; position < positions; position++)
        {
            candidate.buttonChannel[buttonPositions] = channel;
            candidate.buttonPosition[buttonPositions] = position;
            candidate.buttonPositions[buttonPositions] = positions;
            buttonPositions++;
        }
    }

    candidate.buttonCount = buttonPositions;
    for (uint8_t axis = 0; axis < AXIS_COUNT; axis++)
    {
        if (axisChannels[axis] == -1)
        {
            continue;
        }
        const uint8_t source = static_cast<uint8_t>(axisChannels[axis]);
        candidate.axisUsage[candidate.axisCount] = axis;
        candidate.axisChannel[candidate.axisCount] = source;
        candidate.axisInverted[candidate.axisCount] =
            (mappings[source] & (1U << MAPPING_INVERT_BIT)) != 0;
        candidate.axisCount++;
    }

    if (candidate.axisCount == 0 && candidate.buttonCount == 0)
    {
        return false;
    }
    candidate.reportLength = candidate.axisCount * 2 + (candidate.buttonCount + 7) / 8;
    if (candidate.reportLength > MAX_REPORT_LENGTH)
    {
        return false;
    }
    layout = candidate;
    return true;
}

bool validateMappings(const uint16_t mappings[CHANNEL_COUNT])
{
    layout_t layout {};
    return buildLayout(mappings, layout);
}

bool mapChannels(const uint32_t channels[CHANNEL_COUNT], const layout_t &layout,
                 uint8_t *report, size_t reportLength)
{
    if (reportLength != layout.reportLength || reportLength > MAX_REPORT_LENGTH)
    {
        return false;
    }

    uint8_t nextReport[MAX_REPORT_LENGTH] {};
    for (uint8_t axis = 0; axis < layout.axisCount; axis++)
    {
        const uint8_t channel = layout.axisChannel[axis];
        if (channels[channel] == CRSF_CHANNEL_VALUE_UNSET)
        {
            return false;
        }
        int16_t value = mapAxis(channels[channel]);
        if (layout.axisInverted[axis])
        {
            value = static_cast<int16_t>(-1 - static_cast<int32_t>(value));
        }
        nextReport[axis * 2] = static_cast<uint8_t>(static_cast<uint16_t>(value));
        nextReport[axis * 2 + 1] = static_cast<uint8_t>(static_cast<uint16_t>(value) >> 8);
    }

    const uint8_t buttonOffset = layout.axisCount * 2;
    for (uint8_t button = 0; button < layout.buttonCount; button++)
    {
        const uint8_t channel = layout.buttonChannel[button];
        if (channels[channel] == CRSF_CHANNEL_VALUE_UNSET)
        {
            return false;
        }
        const uint32_t constrained = constrainChannel(channels[channel]);
        if (layout.buttonPositions[button] == 1)
        {
            if (constrained >= CRSF_CHANNEL_VALUE_2000)
            {
                nextReport[buttonOffset + button / 8] |= 1U << (button % 8);
            }
            continue;
        }

        const uint32_t span = CRSF_CHANNEL_VALUE_STD_MAX - CRSF_CHANNEL_VALUE_STD_MIN + 1;
        const uint32_t position =
            ((constrained - CRSF_CHANNEL_VALUE_STD_MIN) * layout.buttonPositions[button]) / span;
        if (position == layout.buttonPosition[button])
        {
            nextReport[buttonOffset + button / 8] |= 1U << (button % 8);
        }
    }

    memcpy(report, nextReport, reportLength);
    return true;
}
}
