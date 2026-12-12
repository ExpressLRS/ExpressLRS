#if defined(TARGET_RX)

#include "devServoOutput.h"
#include "devButton.h"
#include "OTA.h"
#include "PWM.h"
#include "config.h"
#include "crsf_protocol.h"
#include "logging.h"
#include "rxtx_intf.h"

#if defined(PLATFORM_ESP32)
#include <driver/periph_ctrl.h>
#endif

// GPIO_PIN_PWM_OUTPUTS_COUNT is limited to HARDWARE_MAX_PWM_OUTPUTS when hardware.json is loaded
static_assert(PWM_MAX_CHANNELS == HARDWARE_MAX_PWM_OUTPUTS, "PWM output arrays and the hardware limit must match");
static int8_t servoPins[PWM_MAX_CHANNELS];
static pwm_channel_t pwmChannels[PWM_MAX_CHANNELS];
static uint16_t pwmChannelValues[PWM_MAX_CHANNELS];
static bool initialized = false;

#if defined(PLATFORM_ESP32)
static DShotRMT *dshotInstances[PWM_MAX_CHANNELS] = {nullptr};
const uint8_t RMT_MAX_CHANNELS = 8;
#endif

// true when the RX has a new channels packet
static volatile bool newChannelsAvailable;
static uint32_t lastUpdate;
// Absolute max failsafe time if no update is received, regardless of LQ
static constexpr uint32_t FAILSAFE_ABS_TIMEOUT_MS = 1000U;
static constexpr uint32_t DISCONNECTED_UPDATE_MS = 10;

// Input channels (one bit each) the packet mode carried when channel data was last applied.
// The packet mode itself can not be used while disconnected, because every rate change resets it
// until the next SYNC packet.
static uint32_t activeInputChannels;
static bool activeInputChannelsKnown = false;

typedef void (*servoWrite_fn)(uint8_t ch, uint16_t us);

// Values of the pwm_output_drive hardware option, one per PWM output
enum eOutputDrive : uint8_t
{
    odDirect = 0,
    odLowSide = 1,  // low-side N-channel MOSFET: flips a signal, but switches a load the right way round
    odInverted = 2, // inverted in every mode, the pin is high while the output is off
};

static eOutputDrive outputDrive(uint8_t ch)
{
    if (ch < PWM_OUTPUT_DRIVE_COUNT)
    {
        const auto drive = PWM_OUTPUT_DRIVE[ch];
        if (drive == odLowSide || drive == odInverted)
        {
            return (eOutputDrive)drive;
        }
    }
    return odDirect;
}

void ICACHE_RAM_ATTR servoNewChannelsAvailable()
{
    newChannelsAvailable = true;
}

uint16_t servoOutputModeToFrequency(eServoOutputMode mode)
{
    switch (mode)
    {
    case som50Hz:
        return 50U;
    case som60Hz:
        return 60U;
    case som100Hz:
        return 100U;
    case som160Hz:
        return 160U;
    case som333Hz:
        return 333U;
    case som400Hz:
        return 400U;
    case som10KHzDuty:
        return 10000U;
    default:
        return 0;
    }
}

static void servoWriteDshot(eServoOutputMode chMode, uint8_t ch, uint16_t us)
{
#if defined(PLATFORM_ESP32)
    // DBGLN("Writing DShot output: us: %u, ch: %d", us, ch);
    if (dshotInstances[ch] == nullptr)
        return;

    // check if we actually want a pulse (for no-pulse failsafe)
    if (us > 0)
    {
        uint16_t dshotVal;
        us = constrain(us, 1000, 2000);
        if (chMode == somDShot)
        {
            if (us == 1000) { // stopped
                dshotVal = DSHOT_CMD_MOTOR_STOP;
            }
            else {
                dshotVal = fmap(us, 1001, 2000, DSHOT_THROTTLE_MIN, DSHOT_THROTTLE_MAX); // Convert PWM signal in us to DShot value
            }
        }
        else // somDShot3D
        {
            if (us == 1500) { // stopped
                dshotVal = DSHOT_CMD_MOTOR_STOP;
            }
            else if (us > 1500) { // forward
                dshotVal = fmap(us, 1501, 2000, 1048, 2047);
            }
            else { // reverse
                dshotVal = fmap(us, 1499, 1000, 48, 1047);
            }
        }
        dshotInstances[ch]->send_dshot_value(dshotVal);
    }
    else
    {
        // getting an actual zero microsecond command means the failsafe mode is no-pulse
        dshotInstances[ch]->set_looping(false);
    }
#endif /* PLATFORM_ESP32 */
}

static void servoWrite(uint8_t ch, uint16_t us)
{
    const rx_config_pwm_t *chConfig = config.GetPwmChannel(ch);
    const eServoOutputMode chMode = (eServoOutputMode)chConfig->val.mode;
    if (chMode >= somSerial)
    {
        // The output was switched to a serial or I2C pin since the outputs were set up (they are only
        // set up once). Leave the pin alone: Serial and Serial2 are restarted on it when the change is
        // committed, the rest takes effect on reboot.
        return;
    }
    if (chMode == somDShot || chMode == somDShot3D)
    {
        servoWriteDshot(chMode, ch, us);
    }
    else if (servoPins[ch] != UNDEF_PIN && pwmChannelValues[ch] != us)
    {
        pwmChannelValues[ch] = us;
        if (chMode == somOnOff)
        {
            const bool on = us > 1500;
            digitalWrite(servoPins[ch], outputDrive(ch) == odInverted ? !on : on);
        }
        else if (chMode == som10KHzDuty)
        {
            PWM.setDuty(pwmChannels[ch], constrain(us, 1000, 2000) - 1000);
        }
        else
        {
            PWM.setMicroseconds(pwmChannels[ch], us);
        }
    }
}

static uint32_t inputChannelsInCurrentMode()
{
    uint32_t channels = 0;
    for (uint8_t ch = 0; ch < CRSF_NUM_CHANNELS; ++ch)
    {
        if (OtaIsChannelInCurrentMode(ch))
        {
            channels |= 1U << ch;
        }
    }
    return channels;
}

/**
 * @brief Record the input channels the packet mode carries, called whenever channel data is applied.
 * Outputs on input channels the mode does not carry are stopped: after the mode changed (e.g. CH16
 * after reconnecting in 8ch instead of 16ch mode), or after the output was remapped to such a channel
 * while connected. They never get a value again, so they would otherwise hold their last pulse for
 * good, failsafe included. Outputs that never started stay at their idle level.
 */
static void updateActiveInputChannels()
{
    activeInputChannels = inputChannelsInCurrentMode();
    activeInputChannelsKnown = true;

    for (int ch = 0 ; ch < GPIO_PIN_PWM_OUTPUTS_COUNT ; ++ch)
    {
        if (!(activeInputChannels & (1U << config.GetPwmChannel(ch)->val.inputChannel)))
        {
            servoWrite(ch, 0);
        }
    }
}

/**
 * @brief Input channels outputs may be driven from
 * Before any channel data has been applied (e.g. connected without model match), the packet mode
 * is the best guess
 */
static uint32_t activeChannels()
{
    return activeInputChannelsKnown ? activeInputChannels : inputChannelsInCurrentMode();
}

static void servosFailsafe()
{
    const uint32_t channels = activeChannels();

    for (int ch = 0 ; ch < GPIO_PIN_PWM_OUTPUTS_COUNT ; ++ch)
    {
        const rx_config_pwm_t *chConfig = config.GetPwmChannel(ch);
        // Leave outputs alone whose input channel the packet mode does not transmit (e.g. CH16 in 8ch
        // mode). They never get a value, so a failsafe write would start them and they would then
        // hold that position for good. Ones that were running are already stopped by
        // updateActiveInputChannels().
        if (!(channels & (1U << chConfig->val.inputChannel)))
        {
            continue;
        }

        if (chConfig->val.failsafeMode == PWMFAILSAFE_SET_POSITION) {
            // Note: Failsafe values do not respect the inverted flag, failsafe values are absolute
            uint16_t us = chConfig->val.failsafe + US_CHANNEL_VALUE_MIN;
            // Always write the failsafe position even if the servo has never been started,
            // so all the servos go to their expected position
            servoWrite(ch, us);
        }
        else if (chConfig->val.failsafeMode == PWMFAILSAFE_NO_PULSES) {
            servoWrite(ch, 0);
        }
        else if (chConfig->val.failsafeMode == PWMFAILSAFE_LAST_POSITION) {
            // do nothing
        }
    }
}

static void servosEnterFailsafe()
{
    newChannelsAvailable = false;
    lastUpdate = 0;

    // Outputs are only allocated after the RX has reached connected once.
    if (initialized)
    {
        servosFailsafe();
    }
}

static void servoCalcAllChannels(servoWrite_fn write)
{
    for (int ch = 0 ; ch < GPIO_PIN_PWM_OUTPUTS_COUNT ; ++ch)
    {
        const rx_config_pwm_t *chConfig = config.GetPwmChannel(ch);
        const unsigned crsfVal = ChannelData[chConfig->val.inputChannel];
        // crsfVal might be unset if this is a switch channel, and it has not been
        // received yet. Delay initializing the servo until the channel is valid
        if (crsfVal == CRSF_CHANNEL_VALUE_UNSET)
        {
            continue;
        }

        uint16_t us;
        if (chConfig->val.stretched)
        {
            if (OtaIsFullRes)
                us = fmap(crsfVal, CRSF_CHANNEL_VALUE_EXT_MIN, CRSF_CHANNEL_VALUE_EXT_MAX, US_CHANNEL_VALUE_MIN, US_CHANNEL_VALUE_MAX);
            else
                us = fmap(crsfVal, CRSF_CHANNEL_VALUE_STD_MIN, CRSF_CHANNEL_VALUE_STD_MAX, US_CHANNEL_VALUE_MIN, US_CHANNEL_VALUE_MAX);
        }
        else
        {
            us = CRSF_to_US(crsfVal);
        }
        // Flip the output around the mid-value if inverted
        // (1500 - usOutput) + 1500
        if (chConfig->val.inverted)
        {
            us = (2 * US_CHANNEL_VALUE_CENTER) - us;
        }
        write(ch, us);
    } /* for each servo */
}

static void servoUsToFailsafeConfig(uint8_t ch, uint16_t us)
{
    rx_config_pwm_t newPwmCh;
    newPwmCh.raw = config.GetPwmChannel(ch)->raw;
    newPwmCh.val.failsafe = constrain(us, US_CHANNEL_VALUE_MIN, US_CHANNEL_VALUE_MAX) - US_CHANNEL_VALUE_MIN;
    //DBGLN("FSCH(%u) us=%u", ch, us);
    config.SetPwmChannelRaw(ch, newPwmCh.raw);
}

void servoCurrentToFailsafeConfig()
{
    servoCalcAllChannels(&servoUsToFailsafeConfig);
}

static void servosUpdate(unsigned long now)
{
    PWM.feedWatchdog();
    if (connectionState != connected || !connectionHasModelMatch || !teamraceHasModelMatch)
    {
        servosEnterFailsafe();
        return;
    }

    if (newChannelsAvailable)
    {
        newChannelsAvailable = false;
        lastUpdate = now;
        // Channel data is only passed on once the packet mode is settled, so it is reliable here
        updateActiveInputChannels();
        servoCalcAllChannels(&servoWrite);
    }     /* if newChannelsAvailable */

    // LQ goes to 0 (100 packets missed in a row)
    // OR last update older than FAILSAFE_ABS_TIMEOUT_MS
    // go to failsafe
    else if (lastUpdate && ((getLq() == 0) || (now - lastUpdate > FAILSAFE_ABS_TIMEOUT_MS)))
    {
        servosFailsafe();
        lastUpdate = 0;
    }
}

static bool initialize()
{
    if (!OPT_HAS_SERVO_OUTPUT)
    {
        return false;
    }

#if defined(PLATFORM_ESP32)
    uint8_t rmtCH = 0;
#endif
    for (int ch = 0; ch < GPIO_PIN_PWM_OUTPUTS_COUNT; ++ch)
    {
        pwmChannelValues[ch] = UINT16_MAX;
        pwmChannels[ch] = -1;
        int8_t pin = GPIO_PIN_PWM_OUTPUTS[ch];
#if defined(DEBUG_LOG) || defined(DEBUG_RCVR_LINKSTATS)
        // Disconnect the debug UART pins if DEBUG_LOG
        if (pin == U0RXD_GPIO_NUM || pin == U0TXD_GPIO_NUM)
        {
            pin = UNDEF_PIN;
        }
#endif
        // Mark servo pins that are being used for serial (or other purposes) as disconnected
        auto mode = (eServoOutputMode)config.GetPwmChannel(ch)->val.mode;
        if (mode >= somSerial)
        {
            pin = UNDEF_PIN;
        }
#if defined(PLATFORM_ESP32)
        else if (mode == somDShot || mode == somDShot3D)
        {
            if (rmtCH < RMT_MAX_CHANNELS)
            {
                auto gpio = (gpio_num_t)pin;
                auto rmtChannel = (rmt_channel_t)rmtCH;
                DBGLN("Initializing DShot: gpio: %u, ch: %d, rmtChannel: %u", gpio, ch, rmtChannel);
                if (pin != GPIO_PIN_BUTTON) // the button keeps its pin until outputs are allocated on connect
                {
                    pinMode(pin, OUTPUT);
                    digitalWrite(pin, outputDrive(ch) == odInverted ? HIGH : LOW);
                }
                dshotInstances[ch] = new DShotRMT(gpio, rmtChannel, outputDrive(ch) != odDirect); // Initialize the DShotRMT instance
                rmtCH++;
            }
            pin = UNDEF_PIN;
        }
#endif
        servoPins[ch] = pin;
        // Initialize all servos to off ASAP, except a pin shared with the button, which
        // stays a button input until outputs are allocated on connect
        if (pin != UNDEF_PIN && pin != GPIO_PIN_BUTTON)
        {
            if (mode == somOnOff)
            {
                DBGLN("Initializing digital output: ch: %d, pin: %d", ch, pin);
            }
            else
            {
                DBGLN("Initializing PWM output: ch: %d, pin: %d", ch, pin);
            }

            pinMode(pin, OUTPUT);
            digitalWrite(pin, outputDrive(ch) == odInverted ? HIGH : LOW);
        }
    }
    return true;
}

static int event()
{
    if (connectionState == wifiUpdate)
    {
        servosEnterFailsafe();
        for (int ch = 0; ch < GPIO_PIN_PWM_OUTPUTS_COUNT; ++ch)
        {
            if (pwmChannels[ch] != -1)
            {
                PWM.release(pwmChannels[ch]);
                pwmChannels[ch] = -1;
            }
#if defined(PLATFORM_ESP32)
            if (dshotInstances[ch] != nullptr)
            {
                delete dshotInstances[ch];
                dshotInstances[ch] = nullptr;
            }
#endif
            servoPins[ch] = UNDEF_PIN;
        }
        return DURATION_NEVER;
    }
    if (connectionState != connected)
    {
        servosEnterFailsafe();
        // When disconnected, return a timeout to feed the ISR watchdog for the PWM signals
        return connectionState == disconnected ? DISCONNECTED_UPDATE_MS : DURATION_IMMEDIATELY;
    }
    if (!initialized && connectionState == connected)
    {
        initialized = true;
        for (int ch = 0; ch < GPIO_PIN_PWM_OUTPUTS_COUNT; ++ch)
        {
            const rx_config_pwm_t *chConfig = config.GetPwmChannel(ch);
            // A pin shared with the button was left as a button input until now, take it over
            const int8_t pin = GPIO_PIN_PWM_OUTPUTS[ch];
            if (pin != UNDEF_PIN && pin == GPIO_PIN_BUTTON
#if defined(PLATFORM_ESP32)
                && (servoPins[ch] != UNDEF_PIN || dshotInstances[ch] != nullptr))
#else
                && servoPins[ch] != UNDEF_PIN)
#endif
            {
                buttonReleasePin();
                pinMode(pin, OUTPUT);
                digitalWrite(pin, outputDrive(ch) == odInverted ? HIGH : LOW);
            }
            const auto frequency = servoOutputModeToFrequency((eServoOutputMode)chConfig->val.mode);
            if (frequency && servoPins[ch] != UNDEF_PIN)
            {
                auto polarity = PWM_POLARITY_NORMAL;
                if (outputDrive(ch) == odInverted)
                {
                    polarity = PWM_POLARITY_INVERTED;
                }
                else if (outputDrive(ch) == odLowSide && chConfig->val.mode != som10KHzDuty)
                {
                    polarity = PWM_POLARITY_INVERTED_IDLE_LOW;
                }
                pwmChannels[ch] = PWM.allocate(servoPins[ch], frequency, polarity);
            }
#if defined(PLATFORM_ESP32)
            else if ((eServoOutputMode)chConfig->val.mode == somDShot || (eServoOutputMode)chConfig->val.mode == somDShot3D)
            {
                dshotInstances[ch]->begin(DSHOT300, false); // Set DShot protocol and bidirectional DShot bool
            }
#endif
        }
    }
    return DURATION_IMMEDIATELY;
}

static int timeout()
{
    servosUpdate(millis());
    // When disconnected, return a timeout to feed the ISR watchdog for the PWM signals
    return connectionState == disconnected ? DISCONNECTED_UPDATE_MS : DURATION_IMMEDIATELY;
}

#if defined(PLATFORM_ESP32)
// High priority constructor function to reset the hardware modules used for PWM/DShot output.
// Restarts can leave PWM/RMT peripherals running; so reset them early in the app start process.
__attribute__((constructor(101))) void resetEsp32PwmDevices()
{
    periph_module_reset(PERIPH_LEDC_MODULE);
    periph_module_reset(PERIPH_RMT_MODULE);
#if SOC_MCPWM_SUPPORTED
    periph_module_reset(PERIPH_PWM0_MODULE);
#if SOC_MCPWM_GROUPS > 1
    periph_module_reset(PERIPH_PWM1_MODULE);
#endif
#endif
}
#endif

device_t ServoOut_device = {
    .initialize = initialize,
    .start = nullptr,
    .event = event,
    .timeout = timeout,
    .subscribe = EVENT_CONNECTION_CHANGED
};

#endif
