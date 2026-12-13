#include <unity.h>

#include "JoystickMapper.h"

static void setChannels(uint32_t *channels)
{
    for (uint8_t channel = 0; channel < USBJoystick::CHANNEL_COUNT; channel++)
    {
        channels[channel] = CRSF_CHANNEL_VALUE_MID;
    }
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

static void test_channels_map_in_required_order()
{
    uint32_t channels[USBJoystick::CHANNEL_COUNT];
    setChannels(channels);
    channels[0] = CRSF_CHANNEL_VALUE_STD_MIN;
    channels[7] = CRSF_CHANNEL_VALUE_STD_MAX;
    channels[8] = CRSF_CHANNEL_VALUE_2000;
    channels[15] = CRSF_CHANNEL_VALUE_2000;

    USBJoystick::report_t report {};
    TEST_ASSERT_TRUE(USBJoystick::mapChannels(channels, report));
    TEST_ASSERT_EQUAL_INT16(USBJoystick::AXIS_MIN, report.axes[0]);
    TEST_ASSERT_EQUAL_INT16(USBJoystick::AXIS_MAX, report.axes[7]);
    TEST_ASSERT_EQUAL_HEX8(0x81, report.buttons);
}

static void test_button_threshold_is_inclusive()
{
    uint32_t channels[USBJoystick::CHANNEL_COUNT];
    setChannels(channels);
    channels[8] = CRSF_CHANNEL_VALUE_2000 - 1;
    channels[9] = CRSF_CHANNEL_VALUE_2000;

    USBJoystick::report_t report {};
    TEST_ASSERT_TRUE(USBJoystick::mapChannels(channels, report));
    TEST_ASSERT_EQUAL_HEX8(0x02, report.buttons);
}

static void test_unset_channel_preserves_existing_report()
{
    uint32_t channels[USBJoystick::CHANNEL_COUNT];
    setChannels(channels);
    channels[4] = CRSF_CHANNEL_VALUE_UNSET;

    USBJoystick::report_t report {};
    report.axes[0] = 1234;
    report.buttons = 0x55;
    const USBJoystick::report_t original = report;

    TEST_ASSERT_FALSE(USBJoystick::mapChannels(channels, report));
    TEST_ASSERT_EQUAL_INT16_ARRAY(original.axes, report.axes, USBJoystick::AXIS_COUNT);
    TEST_ASSERT_EQUAL_HEX8(original.buttons, report.buttons);
}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_axis_mapping_endpoints_and_center);
    RUN_TEST(test_axis_mapping_clamps_extended_range);
    RUN_TEST(test_channels_map_in_required_order);
    RUN_TEST(test_button_threshold_is_inclusive);
    RUN_TEST(test_unset_channel_preserves_existing_report);
    return UNITY_END();
}
