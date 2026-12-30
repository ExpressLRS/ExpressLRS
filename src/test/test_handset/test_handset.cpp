#include <unity.h>
#include "handset.h"

uint32_t ChannelData[CRSF_NUM_CHANNELS];

class TestHandset final : public Handset
{
public:
    void Begin() override {}
    void End() override {}
    void handleInput() override {}
};

static void test_aux_switch_is_sampled_before_override()
{
    TestHandset radio;
    uint32_t channels[CRSF_NUM_CHANNELS] = {};
    radio.setRcChannelsOverrideCallback([](uint32_t values[], size_t) {
        values[AUX2] = CRSF_CHANNEL_VALUE_MID;
    });

    // A centered roll value must not turn off HT or hide the next switch change.
    channels[AUX2] = CRSF_CHANNEL_VALUE_MID + 1;
    radio.PerformChannelOverrides(channels, CRSF_NUM_CHANNELS);
    radio.RCDataReceived(channels, CRSF_NUM_CHANNELS);
    TEST_ASSERT_EQUAL_UINT32(CRSF_CHANNEL_VALUE_MID, ChannelData[AUX2]);
    TEST_ASSERT_TRUE(Handset::isRawAuxActive(AUX2, false));
    TEST_ASSERT_FALSE(Handset::isRawAuxActive(AUX2, true));

    channels[AUX2] = CRSF_CHANNEL_VALUE_MID;
    radio.PerformChannelOverrides(channels, CRSF_NUM_CHANNELS);
    TEST_ASSERT_FALSE(Handset::isRawAuxActive(AUX2, false));
    TEST_ASSERT_TRUE(Handset::isRawAuxActive(AUX2, true));
}

static void test_aux_switch_requires_a_sample()
{
    TestHandset radio;
    uint32_t channels[CRSF_NUM_CHANNELS] = {};
    TEST_ASSERT_FALSE(Handset::isRawAuxActive(AUX1, true));
    radio.PerformChannelOverrides(channels, 5);
    TEST_ASSERT_TRUE(Handset::isRawAuxActive(AUX1, true));
    TEST_ASSERT_FALSE(Handset::isRawAuxActive(AUX2, true));
    TEST_ASSERT_FALSE(Handset::isRawAuxActive(AUX2, false));

    radio.PerformChannelOverrides(channels, CRSF_NUM_CHANNELS);
    TEST_ASSERT_TRUE(Handset::isRawAuxActive(AUX12, true));
    channels[AUX12] = CRSF_CHANNEL_VALUE_2000;
    radio.PerformChannelOverrides(channels, CRSF_NUM_CHANNELS);
    TEST_ASSERT_TRUE(Handset::isRawAuxActive(AUX12, false));
    TEST_ASSERT_FALSE(Handset::isRawAuxActive(CRSF_NUM_CHANNELS, true));

    // A truncated PPM frame must not create a spurious off/on transition.
    radio.PerformChannelOverrides(channels, 5);
    radio.PerformChannelOverrides(channels, 0);
    TEST_ASSERT_TRUE(Handset::isRawAuxActive(AUX12, false));
    Handset::clearRawAuxSwitches();
    TEST_ASSERT_FALSE(Handset::isRawAuxActive(AUX12, false));
    TEST_ASSERT_FALSE(Handset::isRawAuxActive(AUX12, true));
}

void setUp() { Handset::clearRawAuxSwitches(); }
void tearDown() {}

int main()
{
    UNITY_BEGIN();
    RUN_TEST(test_aux_switch_is_sampled_before_override);
    RUN_TEST(test_aux_switch_requires_a_sample);
    return UNITY_END();
}
