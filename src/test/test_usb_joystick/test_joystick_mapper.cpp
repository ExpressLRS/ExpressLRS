#include <unity.h>

#include "JoystickMapper.h"

constexpr uint16_t MAPPING_NONE = 0;
constexpr uint16_t MAPPING_AXIS = 1;
constexpr uint16_t MAPPING_BUTTON = 2;

static uint16_t axisMapping(uint8_t axis, bool inverted = false)
{
    return MAPPING_AXIS | (axis << 2) | (inverted ? (1U << 5) : 0);
}

static uint16_t buttonMapping(uint8_t positions)
{
    return MAPPING_BUTTON | ((positions - 1) << 6);
}

static void setChannels(uint32_t *channels)
{
    for (uint8_t channel = 0; channel < USBJoystick::CHANNEL_COUNT; channel++)
    {
        channels[channel] = CRSF_CHANNEL_VALUE_MID;
    }
}

static void setDefaultMappings(uint16_t *mappings)
{
    for (uint8_t channel = 0; channel < USBJoystick::CHANNEL_COUNT; channel++)
    {
        mappings[channel] = channel < USBJoystick::AXIS_COUNT ? axisMapping(channel) : buttonMapping(1);
    }
}

static int16_t reportAxis(const uint8_t *report, uint8_t axis)
{
    const uint16_t raw = report[axis * 2] | (static_cast<uint16_t>(report[axis * 2 + 1]) << 8);
    return static_cast<int16_t>(raw);
}

static void test_axis_mapping_endpoints_and_center()
{
    TEST_ASSERT_EQUAL_INT16(USBJoystick::AXIS_MIN, USBJoystick::mapAxis(CRSF_CHANNEL_VALUE_STD_MIN));
    TEST_ASSERT_EQUAL_INT16(USBJoystick::AXIS_MAX, USBJoystick::mapAxis(CRSF_CHANNEL_VALUE_STD_MAX));
    TEST_ASSERT_INT_WITHIN(20, 0, USBJoystick::mapAxis(CRSF_CHANNEL_VALUE_MID));
}

static void test_axis_mapping_clamps_extended_range()
{
    TEST_ASSERT_EQUAL_INT16(USBJoystick::AXIS_MIN, USBJoystick::mapAxis(CRSF_CHANNEL_VALUE_EXT_MIN));
    TEST_ASSERT_EQUAL_INT16(USBJoystick::AXIS_MAX, USBJoystick::mapAxis(CRSF_CHANNEL_VALUE_EXT_MAX));
}

static void test_default_mapping_matches_main_objective()
{
    uint16_t mappings[USBJoystick::CHANNEL_COUNT];
    uint32_t channels[USBJoystick::CHANNEL_COUNT];
    setDefaultMappings(mappings);
    setChannels(channels);
    channels[0] = CRSF_CHANNEL_VALUE_STD_MIN;
    channels[7] = CRSF_CHANNEL_VALUE_STD_MAX;
    channels[8] = CRSF_CHANNEL_VALUE_STD_MAX;
    channels[15] = CRSF_CHANNEL_VALUE_STD_MAX;

    USBJoystick::layout_t layout {};
    uint8_t report[USBJoystick::MAX_REPORT_LENGTH] {};
    TEST_ASSERT_TRUE(USBJoystick::buildLayout(mappings, layout));
    TEST_ASSERT_EQUAL_UINT8(8, layout.axisCount);
    TEST_ASSERT_EQUAL_UINT8(8, layout.buttonCount);
    TEST_ASSERT_EQUAL_UINT8(17, layout.reportLength);
    TEST_ASSERT_TRUE(USBJoystick::mapChannels(channels, layout, report, layout.reportLength));
    TEST_ASSERT_EQUAL_INT16(USBJoystick::AXIS_MIN, reportAxis(report, 0));
    TEST_ASSERT_EQUAL_INT16(USBJoystick::AXIS_MAX, reportAxis(report, 7));
    TEST_ASSERT_EQUAL_HEX8(0x81, report[16]);
}

static void test_only_configured_outputs_are_reported()
{
    uint16_t mappings[USBJoystick::CHANNEL_COUNT] {};
    mappings[3] = axisMapping(5, true);
    mappings[9] = buttonMapping(3);

    uint32_t channels[USBJoystick::CHANNEL_COUNT];
    setChannels(channels);
    channels[3] = CRSF_CHANNEL_VALUE_STD_MIN;
    channels[9] = CRSF_CHANNEL_VALUE_STD_MAX;

    USBJoystick::layout_t layout {};
    uint8_t report[USBJoystick::MAX_REPORT_LENGTH] {};
    TEST_ASSERT_TRUE(USBJoystick::buildLayout(mappings, layout));
    TEST_ASSERT_EQUAL_UINT8(1, layout.axisCount);
    TEST_ASSERT_EQUAL_UINT8(3, layout.axisChannel[5]);
    TEST_ASSERT_EQUAL_UINT8(3, layout.buttonCount);
    TEST_ASSERT_EQUAL_UINT8(3, layout.reportLength);
    TEST_ASSERT_TRUE(USBJoystick::mapChannels(channels, layout, report, layout.reportLength));
    TEST_ASSERT_EQUAL_INT16(USBJoystick::AXIS_MAX, reportAxis(report, 0));
    TEST_ASSERT_EQUAL_HEX8(0x04, report[2]);
}

static void test_duplicate_axes_and_empty_layout_are_rejected()
{
    uint16_t mappings[USBJoystick::CHANNEL_COUNT] {};
    USBJoystick::layout_t layout {};
    TEST_ASSERT_FALSE(USBJoystick::buildLayout(mappings, layout));

    mappings[0] = axisMapping(2);
    mappings[1] = axisMapping(2);
    TEST_ASSERT_FALSE(USBJoystick::buildLayout(mappings, layout));
}

static void test_button_capacity_and_invalid_records_are_rejected()
{
    uint16_t mappings[USBJoystick::CHANNEL_COUNT] {};
    for (uint8_t channel = 0; channel < USBJoystick::CHANNEL_COUNT; channel++)
    {
        mappings[channel] = buttonMapping(8);
    }
    TEST_ASSERT_TRUE(USBJoystick::validateMappings(mappings));

    USBJoystick::layout_t layout {};
    TEST_ASSERT_TRUE(USBJoystick::buildLayout(mappings, layout));
    TEST_ASSERT_EQUAL_UINT8(USBJoystick::MAX_BUTTON_COUNT, layout.buttonCount);

    uint32_t channels[USBJoystick::CHANNEL_COUNT];
    setChannels(channels);
    channels[15] = CRSF_CHANNEL_VALUE_STD_MAX;
    uint8_t report[USBJoystick::MAX_REPORT_LENGTH] {};
    TEST_ASSERT_TRUE(USBJoystick::mapChannels(channels, layout, report, layout.reportLength));
    TEST_ASSERT_EQUAL_HEX8(0x80, report[15]);

    mappings[0] = 3;
    TEST_ASSERT_FALSE(USBJoystick::validateMappings(mappings));
    mappings[0] = MAPPING_NONE | 0xFE00;
    TEST_ASSERT_FALSE(USBJoystick::validateMappings(mappings));
}

static void test_one_position_button_uses_high_threshold()
{
    uint16_t mappings[USBJoystick::CHANNEL_COUNT] {};
    mappings[0] = buttonMapping(1);
    USBJoystick::layout_t layout {};
    TEST_ASSERT_TRUE(USBJoystick::buildLayout(mappings, layout));

    uint32_t channels[USBJoystick::CHANNEL_COUNT];
    setChannels(channels);
    uint8_t report[USBJoystick::MAX_REPORT_LENGTH] {};
    channels[0] = CRSF_CHANNEL_VALUE_2000 - 1;
    TEST_ASSERT_TRUE(USBJoystick::mapChannels(channels, layout, report, layout.reportLength));
    TEST_ASSERT_EQUAL_HEX8(0, report[0]);
    channels[0] = CRSF_CHANNEL_VALUE_2000;
    TEST_ASSERT_TRUE(USBJoystick::mapChannels(channels, layout, report, layout.reportLength));
    TEST_ASSERT_EQUAL_HEX8(1, report[0]);
}

static void test_position_boundaries_select_exactly_one_button()
{
    uint16_t mappings[USBJoystick::CHANNEL_COUNT] {};
    mappings[0] = buttonMapping(3);
    USBJoystick::layout_t layout {};
    TEST_ASSERT_TRUE(USBJoystick::buildLayout(mappings, layout));

    uint32_t channels[USBJoystick::CHANNEL_COUNT];
    setChannels(channels);
    const uint32_t values[] = {
        CRSF_CHANNEL_VALUE_EXT_MIN,
        CRSF_CHANNEL_VALUE_MID,
        CRSF_CHANNEL_VALUE_EXT_MAX
    };
    const uint8_t expected[] = {0x01, 0x02, 0x04};
    uint8_t report[USBJoystick::MAX_REPORT_LENGTH] {};
    for (uint8_t index = 0; index < 3; index++)
    {
        channels[0] = values[index];
        TEST_ASSERT_TRUE(USBJoystick::mapChannels(channels, layout, report, layout.reportLength));
        TEST_ASSERT_EQUAL_HEX8(expected[index], report[0]);
    }
}

static void test_unset_mapped_channel_preserves_existing_report()
{
    uint16_t mappings[USBJoystick::CHANNEL_COUNT] {};
    mappings[2] = axisMapping(0);
    USBJoystick::layout_t layout {};
    TEST_ASSERT_TRUE(USBJoystick::buildLayout(mappings, layout));

    uint32_t channels[USBJoystick::CHANNEL_COUNT];
    setChannels(channels);
    channels[2] = CRSF_CHANNEL_VALUE_UNSET;
    uint8_t report[USBJoystick::MAX_REPORT_LENGTH] = {0x34, 0x12};
    TEST_ASSERT_FALSE(USBJoystick::mapChannels(channels, layout, report, layout.reportLength));
    TEST_ASSERT_EQUAL_UINT8(0x34, report[0]);
    TEST_ASSERT_EQUAL_UINT8(0x12, report[1]);
}

static void test_report_change_threshold_filters_mapped_channels_only()
{
    uint16_t mappings[USBJoystick::CHANNEL_COUNT] {};
    mappings[0] = axisMapping(0);
    mappings[8] = buttonMapping(1);
    USBJoystick::layout_t layout {};
    TEST_ASSERT_TRUE(USBJoystick::buildLayout(mappings, layout));

    uint32_t previous[USBJoystick::CHANNEL_COUNT];
    uint32_t channels[USBJoystick::CHANNEL_COUNT];
    setChannels(previous);
    setChannels(channels);

    channels[5] += 100;
    TEST_ASSERT_FALSE(USBJoystick::channelsChanged(channels, previous, layout));

    channels[0] += 2;
    TEST_ASSERT_FALSE(USBJoystick::channelsChanged(channels, previous, layout));
    channels[0]++;
    TEST_ASSERT_TRUE(USBJoystick::channelsChanged(channels, previous, layout));
    TEST_ASSERT_FALSE(USBJoystick::channelsChanged(channels, previous, layout, 3));

    channels[0] = previous[0];
    channels[8] += 3;
    TEST_ASSERT_TRUE(USBJoystick::channelsChanged(channels, previous, layout));
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_axis_mapping_endpoints_and_center);
    RUN_TEST(test_axis_mapping_clamps_extended_range);
    RUN_TEST(test_default_mapping_matches_main_objective);
    RUN_TEST(test_only_configured_outputs_are_reported);
    RUN_TEST(test_duplicate_axes_and_empty_layout_are_rejected);
    RUN_TEST(test_button_capacity_and_invalid_records_are_rejected);
    RUN_TEST(test_one_position_button_uses_high_threshold);
    RUN_TEST(test_position_boundaries_select_exactly_one_button);
    RUN_TEST(test_unset_mapped_channel_preserves_existing_report);
    RUN_TEST(test_report_change_threshold_filters_mapped_channels_only);
    return UNITY_END();
}
