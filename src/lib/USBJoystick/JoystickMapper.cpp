#include "JoystickMapper.h"

#include <algorithm>
#include <cstring>

namespace USBJoystick
{
namespace
{
constexpr uint16_t MAPPING_UNUSED_MASK = 0xFE00;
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
    memset(candidate.axisChannel, NO_CHANNEL, sizeof(candidate.axisChannel));
    memset(candidate.buttonBase, NO_CHANNEL, sizeof(candidate.buttonBase));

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
            if (candidate.axisChannel[axis] != NO_CHANNEL || (raw >> MAPPING_POSITIONS_SHIFT) != 0)
            {
                return false;
            }
            candidate.axisChannel[axis] = channel;
            candidate.invertedAxes |= (raw & (1U << MAPPING_INVERT_BIT)) ? (1U << axis) : 0;
            candidate.axisCount++;
            continue;
        }

        if (((raw >> MAPPING_AXIS_SHIFT) & 0x07) != 0 || (raw & (1U << MAPPING_INVERT_BIT)) != 0)
        {
            return false;
        }
        const uint8_t positions = ((raw >> MAPPING_POSITIONS_SHIFT) & MAPPING_POSITIONS_MASK) + 1;
        if (candidate.buttonCount + positions > MAX_BUTTON_COUNT)
        {
            return false;
        }
        candidate.buttonBase[channel] = candidate.buttonCount;
        candidate.buttonPositions[channel] = positions;
        candidate.buttonCount += positions;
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

bool channelsChanged(const uint32_t channels[CHANNEL_COUNT],
                     const uint32_t previous[CHANNEL_COUNT], const layout_t &layout,
                     uint32_t threshold)
{
    for (uint8_t channel = 0; channel < CHANNEL_COUNT; channel++)
    {
        const bool mapped = layout.buttonBase[channel] != NO_CHANNEL;
        bool axisMapped = false;
        for (uint8_t axis = 0; axis < AXIS_COUNT; axis++)
        {
            axisMapped |= layout.axisChannel[axis] == channel;
        }
        if (!mapped && !axisMapped)
        {
            continue;
        }

        const uint32_t currentValue = channels[channel];
        const uint32_t previousValue = previous[channel];
        const uint32_t difference = currentValue > previousValue
            ? currentValue - previousValue
            : previousValue - currentValue;
        if (currentValue == CRSF_CHANNEL_VALUE_UNSET || previousValue == CRSF_CHANNEL_VALUE_UNSET ||
            difference > threshold)
        {
            return true;
        }
    }
    return false;
}

bool mapChannels(const uint32_t channels[CHANNEL_COUNT], const layout_t &layout,
                 uint8_t *report, size_t reportLength)
{
    if (reportLength != layout.reportLength || reportLength > MAX_REPORT_LENGTH)
    {
        return false;
    }

    uint8_t nextReport[MAX_REPORT_LENGTH] {};
    uint8_t outputAxis = 0;
    for (uint8_t axis = 0; axis < AXIS_COUNT; axis++)
    {
        const uint8_t channel = layout.axisChannel[axis];
        if (channel == NO_CHANNEL)
        {
            continue;
        }
        if (channels[channel] == CRSF_CHANNEL_VALUE_UNSET)
        {
            return false;
        }
        int16_t value = mapAxis(channels[channel]);
        if (layout.invertedAxes & (1U << axis))
        {
            value = static_cast<int16_t>(-1 - static_cast<int32_t>(value));
        }
        nextReport[outputAxis * 2] = static_cast<uint8_t>(static_cast<uint16_t>(value));
        nextReport[outputAxis * 2 + 1] = static_cast<uint8_t>(static_cast<uint16_t>(value) >> 8);
        outputAxis++;
    }

    const uint8_t buttonOffset = layout.axisCount * 2;
    for (uint8_t channel = 0; channel < CHANNEL_COUNT; channel++)
    {
        if (layout.buttonBase[channel] == NO_CHANNEL)
        {
            continue;
        }
        if (channels[channel] == CRSF_CHANNEL_VALUE_UNSET)
        {
            return false;
        }
        const uint32_t constrained = constrainChannel(channels[channel]);
        const uint8_t positions = layout.buttonPositions[channel];
        const uint8_t position = positions == 1
            ? (constrained >= CRSF_CHANNEL_VALUE_2000 ? 0 : NO_CHANNEL)
            : ((constrained - CRSF_CHANNEL_VALUE_STD_MIN) * positions) /
              (CRSF_CHANNEL_VALUE_STD_MAX - CRSF_CHANNEL_VALUE_STD_MIN + 1);
        if (position == NO_CHANNEL)
        {
            continue;
        }
        const uint8_t button = layout.buttonBase[channel] + position;
        nextReport[buttonOffset + button / 8] |= 1U << (button % 8);
    }

    memcpy(report, nextReport, reportLength);
    return true;
}
}
