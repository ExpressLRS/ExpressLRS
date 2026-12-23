#include <cstdint>

#include <unity.h>

#include "targets.h"
#include "common.h"
#include "elrs_eeprom.h"
#include "options.h"
#include "OTA.h"

// rx_config_pwm_t is only declared for receivers. Its dependencies are included above,
// without TARGET_RX, as the native build expects
#define TARGET_RX 1
#include "config.h"
#undef TARGET_RX

static_assert(sizeof(rx_config_pwm_t) == sizeof(uint32_t), "rx_config_pwm_t must stay 32 bits");

// The mode bits: 4 at bit 16, and modeHigh at bit 24
static constexpr uint32_t MODE_BITS = (0x0FU << 16) | (1U << 24);
// Every other field set, so a mode write that touches them shows up
static constexpr uint32_t OTHER_FIELDS = ~MODE_BITS;

void test_mode_round_trips_all_modes()
{
    for (uint8_t mode = som50Hz; mode <= somSerial2TX; mode++)
    {
        rx_config_pwm_t pwm;
        pwm.raw = OTHER_FIELDS;
        pwm.setMode(mode);

        TEST_ASSERT_EQUAL_UINT8_MESSAGE(mode, pwm.getMode(), "getMode() after setMode()");
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(OTHER_FIELDS, pwm.raw & ~MODE_BITS, "setMode() changed another field");

        // Through raw too, as the config is stored and sent to the web UI
        rx_config_pwm_t copy;
        copy.raw = pwm.raw;
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(mode, copy.getMode(), "getMode() after copying raw");
    }
}

void test_mode_bit_positions_match_web_ui()
{
    // connections-panel.js: ((config >> 16) & 15) | (((config >> 24) & 1) << 4)
    rx_config_pwm_t pwm;
    pwm.raw = 0;

    pwm.setMode(somSerial1TX);  // 15
    TEST_ASSERT_EQUAL_HEX32(0x0FU << 16, pwm.raw);

    pwm.setMode(somSerial2RX);  // 16
    TEST_ASSERT_EQUAL_HEX32(1U << 24, pwm.raw);

    pwm.setMode(somSerial2TX);  // 17
    TEST_ASSERT_EQUAL_HEX32((1U << 16) | (1U << 24), pwm.raw);

    pwm.setMode(som50Hz);       // back to 0 clears bit 24
    TEST_ASSERT_EQUAL_HEX32(0, pwm.raw);
}

void test_raw_with_bit24_clear_reads_back_unchanged()
{
    // A config from before modeHigh existed: bit 24 was part of the unused bits and is 0
    for (uint8_t mode = som50Hz; mode <= somSerial1TX; mode++)
    {
        const uint32_t raw = (OTHER_FIELDS & ~(1U << 24)) | ((uint32_t)mode << 16);
        rx_config_pwm_t pwm;
        pwm.raw = raw;

        TEST_ASSERT_EQUAL_UINT8_MESSAGE(mode, pwm.getMode(), "existing mode read back differently");
        TEST_ASSERT_EQUAL_UINT8(mode, pwm.val.mode);

        // Writing the same mode back must not change the stored value
        pwm.setMode(pwm.getMode());
        TEST_ASSERT_EQUAL_HEX32_MESSAGE(raw, pwm.raw, "raw changed by setMode(getMode())");
    }
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    UNITY_BEGIN();
    RUN_TEST(test_mode_round_trips_all_modes);
    RUN_TEST(test_mode_bit_positions_match_web_ui);
    RUN_TEST(test_raw_with_bit24_clear_reads_back_unchanged);
    return UNITY_END();
}
