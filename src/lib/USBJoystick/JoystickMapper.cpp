#include "JoystickMapper.h"

#include <algorithm>

namespace USBJoystick
{
int16_t mapAxis(uint32_t value)
{
    const uint32_t constrained = std::min<uint32_t>(
        std::max<uint32_t>(value, CRSF_CHANNEL_VALUE_STD_MIN),
        CRSF_CHANNEL_VALUE_STD_MAX);
    const int64_t span = CRSF_CHANNEL_VALUE_STD_MAX - CRSF_CHANNEL_VALUE_STD_MIN;
    const int64_t outputSpan = static_cast<int64_t>(AXIS_MAX) - AXIS_MIN;
    return static_cast<int16_t>(AXIS_MIN +
        (static_cast<int64_t>(constrained - CRSF_CHANNEL_VALUE_STD_MIN) * outputSpan + span / 2) / span);
}

bool mapChannels(const uint32_t channels[CHANNEL_COUNT], report_t &report)
{
    for (uint8_t channel = 0; channel < CHANNEL_COUNT; channel++)
    {
        if (channels[channel] == CRSF_CHANNEL_VALUE_UNSET)
        {
            return false;
        }
    }

    for (uint8_t axis = 0; axis < AXIS_COUNT; axis++)
    {
        report.axes[axis] = mapAxis(channels[axis]);
    }

    report.buttons = 0;
    for (uint8_t button = 0; button < BUTTON_COUNT; button++)
    {
        if (channels[AXIS_COUNT + button] >= CRSF_CHANNEL_VALUE_2000)
        {
            report.buttons |= 1U << button;
        }
    }
    return true;
}
}
