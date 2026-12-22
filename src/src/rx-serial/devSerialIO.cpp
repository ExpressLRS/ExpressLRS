#include "targets.h"

#if defined(TARGET_RX)

#include "OTA.h"
#include "SerialIO.h"
#include "common.h"
#include "config.h"
#include "crsf_protocol.h"
#include "device.h"
#include "devWIFI.h"
#if defined(USE_USB_JOYSTICK)
#include "devUSBJoystick.h"
#endif

#define NO_SERIALIO_INTERVAL 1000

extern SerialIO *serialIO;
extern void reconfigureSerial();
#if defined(PLATFORM_ESP32)
extern SerialIO *serial1IO;
extern void reconfigureSerial1();
#endif

enum teamraceOutputInhibitState_e {
    troiPass = 0,               // Allow all packets through, normal operation
    troiDisableAwaitConfirm,    // Have received one packet with another model selected, awaiting confirm to Inhibit
    troiInhibit,                // Inhibit all output
    troiEnableAwaitConfirm,     // Have received one packet with this model selected, awaiting confirm to Pass
};

typedef struct devserial_ctx_s {
  SerialIO **io;
  uint8_t (*getProtocol)();
  uint32_t (*getOutputPins)();
  void (*reconfigure)();
  uint8_t protocol;
  uint32_t outputPins;
  bool frameAvailable;
  bool frameMissed;
  connectionState_e lastConnectionState;
  uint8_t lastTeamracePosition;
  teamraceOutputInhibitState_e teamraceOutputInhibitState;
} devserial_ctx_t;

static devserial_ctx_t serial0;
#if defined(PLATFORM_ESP32)
static devserial_ctx_t serial1;
#endif

void ICACHE_RAM_ATTR crsfRCFrameAvailable()
{
    serial0.frameAvailable = true;
#if defined(PLATFORM_ESP32)
    serial1.frameAvailable = true;
#endif
#if defined(USE_USB_JOYSTICK)
    rxUSBJoystickFrameAvailable();
#endif
}

void ICACHE_RAM_ATTR crsfRCFrameMissed()
{
    serial0.frameMissed = true;
#if defined(PLATFORM_ESP32)
    serial1.frameMissed = true;
#endif
}

static uint8_t getSerial0Protocol()
{
    return config.GetSerialProtocol();
}

// One bit per output that is set to this mode
static uint32_t getOutputsInMode(eServoOutputMode mode)
{
    uint32_t outputs = 0;
    for (uint8_t ch = 0; ch < GPIO_PIN_PWM_OUTPUTS_COUNT; ch++)
    {
        if (config.GetPwmChannel(ch)->val.mode == mode)
        {
            outputs |= 1UL << ch;
        }
    }
    return outputs;
}

static uint32_t getSerial0OutputPins()
{
    return getOutputsInMode(somSerial);
}

#if defined(PLATFORM_ESP32)
static uint8_t getSerial1Protocol()
{
    return config.GetSerial1Protocol();
}

static uint32_t getSerial1OutputPins()
{
    static_assert(PWM_MAX_CHANNELS <= 16, "RX and TX outputs are packed into one uint32_t");
    return getOutputsInMode(somSerial1RX) | (getOutputsInMode(somSerial1TX) << 16);
}
#endif

static int start()
{
    serial0.io = &serialIO;
    serial0.getProtocol = getSerial0Protocol;
    serial0.getOutputPins = getSerial0OutputPins;
    serial0.reconfigure = reconfigureSerial;
    serial0.protocol = getSerial0Protocol();
    serial0.outputPins = getSerial0OutputPins();
    serial0.lastConnectionState = disconnected;
#if defined(PLATFORM_ESP32)
    serial1.io = &serial1IO;
    serial1.getProtocol = getSerial1Protocol;
    serial1.getOutputPins = getSerial1OutputPins;
    serial1.reconfigure = reconfigureSerial1;
    serial1.protocol = getSerial1Protocol();
    serial1.outputPins = getSerial1OutputPins();
    serial1.lastConnectionState = disconnected;
#endif

    return DURATION_IMMEDIATELY;
}

static int event(devserial_ctx_t *ctx)
{
    bool restartTimeout = false;

    // The serial protocol or the outputs used as its pins changed and have been committed to
    // config, replace the SerialIO. timeout() may have stopped itself if the old SerialIO sends
    // RC frames itself, so restart it for the new one
    const uint8_t protocol = ctx->getProtocol();
    const uint32_t outputPins = ctx->getOutputPins();
    if (ctx->protocol != protocol || ctx->outputPins != outputPins)
    {
        ctx->protocol = protocol;
        ctx->outputPins = outputPins;
        ctx->reconfigure();
        restartTimeout = true;
    }

    if ((*(ctx->io)) != nullptr)
    {
        if (ctx->lastConnectionState != connectionState)
        {
            (*(ctx->io))->setFailsafe(connectionState == disconnected);
        }
        (*(ctx->io))->event();
    }

    ctx->lastConnectionState = connectionState;

    if (connectionState == wifiUpdate)
    {
        return DURATION_NEVER;
    }
    if (restartTimeout || (wifiModeActive && *(ctx->io) != nullptr && (*(ctx->io))->sendImmediateRC()))
    {
        return DURATION_IMMEDIATELY;
    }
    return DURATION_IGNORE;
}

static int event0()
{
    return event(&serial0);
}

#if defined(PLATFORM_ESP32)
static int event1()
{
    return event(&serial1);
}
#endif

/***
 * @brief: Convert the current TeamraceChannel value to the appropriate config value for comparison
*/
static uint8_t teamraceChannelToConfigValue()
{
    // SWITCH3b is 1,2,3,4,5,6,x,Mid
    //             0 1 2 3 4 5    7
    // Config values are Disabled,1,2,3,Mid,4,5,6
    //                      0     1 2 3  4  5 6 7
    uint8_t retVal = CRSF_to_SWITCH3b(ChannelData[config.GetTeamraceChannel()]);
    switch (retVal)
    {
        case 0: // passthrough
        case 1: // passthrough
        case 2:
            return retVal + 1;
        case 3: // passthrough
        case 4: // passthrough
        case 5:
            return retVal + 2;
        case 7:
            return 4; // "Mid"
        default:
            // CRSF_to_SWITCH3b should only return 0-5,7 but we must return a value
            return 0;
    }
}

/***
 * @brief: Determine if FrameAvailable and it should be sent to FC
 * @return: TRUE if a new frame is available and should be processed
*/
static bool confirmFrameAvailable(devserial_ctx_t *ctx)
{
    // ModelMatch failure always prevents passing the frame on
    if (!connectionHasModelMatch)
        return false;

    constexpr uint8_t CONFIG_TEAMRACE_POS_OFF = 0;
    if (config.GetTeamracePosition() == CONFIG_TEAMRACE_POS_OFF)
    {
        ctx->teamraceOutputInhibitState = troiPass;
        return true;
    }

    // Pass the packet on if in troiPass (of course) or
    // troiDisableAwaitConfirm (keep sending channels until the teamracepos stabilizes)
    bool retVal = ctx->teamraceOutputInhibitState < troiInhibit;

    uint8_t newTeamracePosition = teamraceChannelToConfigValue();

    switch (ctx->teamraceOutputInhibitState)
    {
        case troiPass:
            // User appears to be switching away from this model, wait for confirm
            if (newTeamracePosition != config.GetTeamracePosition())
                ctx->teamraceOutputInhibitState = troiDisableAwaitConfirm;
            break;

        case troiDisableAwaitConfirm:
            // Must receive the same new position twice in a row for state to change
            if (ctx->lastTeamracePosition == newTeamracePosition)
            {
                if (newTeamracePosition != config.GetTeamracePosition())
                    ctx->teamraceOutputInhibitState = troiInhibit; // disable output
                else
                    ctx->teamraceOutputInhibitState = troiPass; // return to normal
            }
            break;

        case troiInhibit:
            // User appears to be switching to this model, wait for confirm
            if (newTeamracePosition == config.GetTeamracePosition())
                ctx->teamraceOutputInhibitState = troiEnableAwaitConfirm;
            break;

        case troiEnableAwaitConfirm:
            // Must receive the same new position twice in a row for state to change
            if (ctx->lastTeamracePosition == newTeamracePosition)
            {
                if (newTeamracePosition == config.GetTeamracePosition())
                    ctx->teamraceOutputInhibitState = troiPass; // return to normal
                else
                    ctx->teamraceOutputInhibitState = troiInhibit; // back to disabled
            }
            break;
    }

    ctx->lastTeamracePosition = newTeamracePosition;
    // troiPass or troiDisablePending indicate the model is selected still,
    // however returning true if troiDisablePending means this RX could send
    // telemetry and we do not want that
    teamraceHasModelMatch = ctx->teamraceOutputInhibitState == troiPass;
    return retVal;
}

static void copyChannelData(uint32_t *localChannelData)
{
    // Copy the current ChannelData to a local buffer as we don't know how many accesses
    // there will be to each channel slot in the array, and the global buffer may be updated
    // in-between access to each channel slot.
    for (unsigned i = 0; i < CRSF_NUM_CHANNELS; i++)
    {
        const uint32_t crsfVal = ChannelData[i];
        localChannelData[i] = (crsfVal == CRSF_CHANNEL_VALUE_UNSET) ? CRSF_CHANNEL_VALUE_EXT_MIN : crsfVal;
    }
}

// Consume the frame flags and send the channels. Only call this from the path that
// sends for this driver (the tock for immediate drivers, the timeout for the others),
// so the other path cannot clear the flags before the frame is sent.
// The flags and ChannelData are updated from ISRs, so callers outside an ISR pass
// lockFlags to snapshot them atomically.
static int sendRCData(devserial_ctx_t *ctx, uint32_t *localChannelData, bool lockFlags)
{
    if (lockFlags)
    {
        noInterrupts();
    }
    const bool missed = ctx->frameMissed;
    ctx->frameMissed = false;
    const bool available = ctx->frameAvailable;
    ctx->frameAvailable = false;
    // The flags are only set while ChannelData is complete. If it is incomplete now, it
    // was reset after they were set (re-sync or switch mode change), so they refer to
    // channel values that no longer exist.
    const bool stale = !OtaIsChannelDataComplete(ChannelData);
    if (lockFlags)
    {
        copyChannelData(localChannelData);
        interrupts();
    }

    const bool sendChannels = !stale && available && confirmFrameAvailable(ctx);
    const bool reportMissed = !stale && missed;
    return (*(ctx->io))->sendRCFrame(sendChannels, reportMissed, localChannelData);
}

static bool sendsImmediateRC(devserial_ctx_t *ctx)
{
    return *(ctx->io) != nullptr && (*(ctx->io))->sendImmediateRC();
}

// Called from the tock ISR, so must not re-enable interrupts
void sendImmediateRC()
{
    // HardwareSerial takes a FreeRTOS lock. WiFi keeps the UARTs live,
    // but moves CRSF output out of the radio timer ISR.
    if (wifiModeActive || connectionState == serialUpdate)
    {
        return;
    }

    const bool sendSerial0 = sendsImmediateRC(&serial0);
#if defined(PLATFORM_ESP32)
    const bool sendSerial1 = sendsImmediateRC(&serial1);
#else
    constexpr bool sendSerial1 = false;
#endif
    if (!sendSerial0 && !sendSerial1)
    {
        return;
    }

    WORD_ALIGNED_ATTR uint32_t localChannelData[CRSF_NUM_CHANNELS];
    copyChannelData(localChannelData);

    if (sendSerial0)
    {
        sendRCData(&serial0, localChannelData, false);
    }
#if defined(PLATFORM_ESP32)
    if (sendSerial1)
    {
        sendRCData(&serial1, localChannelData, false);
    }
#endif
}

void handleSerialIO()
{
    // still get telemetry and send link stats if there's no model match
    if (serial0.io != nullptr && *(serial0.io) != nullptr)
    {
        (*(serial0.io))->processSerialInput();
        (*(serial0.io))->sendQueuedData((*(serial0.io))->getMaxSerialWriteSize());
    }
#if defined(PLATFORM_ESP32)
    if (serial1.io != nullptr && *(serial1.io) != nullptr)
    {
        (*(serial1.io))->processSerialInput();
        (*(serial1.io))->sendQueuedData((*(serial1.io))->getMaxSerialWriteSize());
    }
#endif
}

static int timeout(devserial_ctx_t *ctx)
{
    if (*(ctx->io) == nullptr)
    {
        return NO_SERIALIO_INTERVAL;
    }

    // stop callbacks when serial driver wants immediate sends outside WiFi mode or during an update
    if (((*(ctx->io))->sendImmediateRC() && (!wifiModeActive || connectionState == wifiUpdate)) || connectionState == serialUpdate)
    {
        return DURATION_NEVER;
    }

    WORD_ALIGNED_ATTR uint32_t localChannelData[CRSF_NUM_CHANNELS];
    return sendRCData(ctx, localChannelData, true);
}

static int timeout0()
{
    return timeout(&serial0);
}

#if defined(PLATFORM_ESP32)
static int timeout1()
{
    return timeout(&serial1);
}
#endif

device_t Serial0_device = {
    .initialize = nullptr,
    .start = start,
    .event = event0,
    .timeout = timeout0,
    .subscribe = EVENT_CONNECTION_CHANGED | EVENT_CONFIG_MODEL_CHANGED | EVENT_CONFIG_SERIAL_CHANGE | EVENT_CONFIG_PWM_CHANGE
};

#if defined(PLATFORM_ESP32)
device_t Serial1_device = {
    .initialize = nullptr,
    .start = start,
    .event = event1,
    .timeout = timeout1,
    .subscribe = EVENT_CONNECTION_CHANGED | EVENT_CONFIG_MODEL_CHANGED | EVENT_CONFIG_SERIAL_CHANGE | EVENT_CONFIG_PWM_CHANGE
};
#endif

#endif
