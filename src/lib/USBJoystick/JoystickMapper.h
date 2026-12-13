#pragma once

#include <cstdint>

#include "crsf_protocol.h"

namespace USBJoystick
{
constexpr uint8_t AXIS_COUNT = 8;
constexpr uint8_t BUTTON_COUNT = 8;
constexpr uint8_t CHANNEL_COUNT = AXIS_COUNT + BUTTON_COUNT;
constexpr int16_t AXIS_MIN = -32768;
constexpr int16_t AXIS_MAX = 32767;

typedef struct __attribute__((packed))
{
    int16_t axes[AXIS_COUNT];
    uint8_t buttons;
} report_t;

static_assert(sizeof(report_t) == 17, "USB joystick HID report must contain eight 16-bit axes and one button byte");

int16_t mapAxis(uint32_t value);
bool mapChannels(const uint32_t channels[CHANNEL_COUNT], report_t &report);
}
