#include "targets.h"
#if defined(TARGET_TX)
#include "common.h"
#include "devADC.h"

#if defined(PLATFORM_ESP32)
#include <driver/adc.h>
#include <esp_adc_cal.h>
#endif

#define ADC_READING_PERIOD_MS 20
#define ADC_STALE_MS 100

static volatile int analogReadings[ADC_MAX_DEVICES];

#if defined(PLATFORM_ESP32)
/*
 * ADC2 is shared with Wi-Fi. On the ESP32 every ADC2 read fails once Wi-Fi is started; on later
 * chips a hardware arbiter gives Wi-Fi priority, so only some reads fail. analogReadMilliVolts()
 * turns a failed read into a raw 0, which on a joystick is a key press, so read ADC2 directly
 * and only accept good readings. Returns false if the read failed.
 */
static bool readMilliVolts(int8_t pin, int *mv)
{
    const int8_t channel = digitalPinToAnalogChannel(pin);
    if (channel < SOC_ADC_MAX_CHANNEL_NUM)
    {
        *mv = analogReadMilliVolts(pin); // ADC1 is not shared
        return true;
    }
    static esp_adc_cal_characteristics_t chars;
    static bool characterized = false;
    const adc_bits_width_t width = (adc_bits_width_t)(ADC_WIDTH_MAX - 1);
    if (!characterized)
    {
        // same attenuation and Vref as analogReadMilliVolts() and the joystick thresholds
        adc2_config_channel_atten((adc2_channel_t)(channel - SOC_ADC_MAX_CHANNEL_NUM), ADC_ATTEN_DB_11);
        esp_adc_cal_characterize(ADC_UNIT_2, ADC_ATTEN_DB_11, width, 1100, &chars);
        characterized = true;
    }
    int raw;
    if (adc2_get_raw((adc2_channel_t)(channel - SOC_ADC_MAX_CHANNEL_NUM), width, &raw) != ESP_OK)
    {
        return false;
    }
    *mv = esp_adc_cal_raw_to_voltage(raw, &chars);
    return true;
}
#endif

int getADCReading(adc_reading reading)
{
    return analogReadings[reading];
}

static int start()
{
#if defined(GPIO_PIN_JOYSTICK)
    if (GPIO_PIN_JOYSTICK != UNDEF_PIN)
    {
        return DURATION_IMMEDIATELY;
    }
#endif
#if defined(GPIO_PIN_PA_PDET)
    if (GPIO_PIN_PA_PDET != UNDEF_PIN)
    {
        return DURATION_IMMEDIATELY;
    }
#endif
    return DURATION_NEVER;
}

static int timeout()
{
    extern volatile bool busyTransmitting;
    static bool fullWait = true;

    // if called because of a full-timeout and the main loop is transmitting then we will
    // leave the fullWait flag true and return with an immediate timeout so we can wait for
    // the main loop to finish transmitting, which will pop us into the next state.
    if (fullWait && busyTransmitting && connectionState < MODE_STATES) return DURATION_IMMEDIATELY;
    fullWait = false;

    // If the main loop is NOT transmitting then return with an immediate timeout until it transitions
    // to transmitting
    if (!busyTransmitting && connectionState < MODE_STATES) return DURATION_IMMEDIATELY;

    // If we reach this point we are assured that the main loop has just transitioned from
    // not transmitting to transmitting, so it's safe to read the ADC
#if defined(GPIO_PIN_JOYSTICK)
    if (GPIO_PIN_JOYSTICK != UNDEF_PIN)
    {
#if defined(PLATFORM_ESP32)
        // Keep the last good reading across the odd failed one, but don't hold a stale
        // key down if reads keep failing (ADC2 under Wi-Fi on the ESP32): -1 matches no key
        static uint32_t lastGoodMs = 0;
        int mv;
        if (readMilliVolts(GPIO_PIN_JOYSTICK, &mv))
        {
            analogReadings[ADC_JOYSTICK] = mv;
            lastGoodMs = millis();
        }
        else if (millis() - lastGoodMs > ADC_STALE_MS)
        {
            analogReadings[ADC_JOYSTICK] = -1;
        }
#else
        analogReadings[ADC_JOYSTICK] = analogRead(GPIO_PIN_JOYSTICK);
#endif
    }
#endif
#if defined(GPIO_PIN_PA_PDET)
    if (GPIO_PIN_PA_PDET != UNDEF_PIN)
    {
        analogReadings[ADC_PA_PDET] = analogReadMilliVolts(GPIO_PIN_PA_PDET);
    }
#endif
    fullWait = true;
    return ADC_READING_PERIOD_MS;
}

device_t ADC_device = {
    .initialize = nullptr,
    .start = start,
    .event = nullptr,
    .timeout = timeout,
};
#endif
