#include "devBLE.h"

#if defined(PLATFORM_ESP32)

#include "handset.h"
#include "crsf_protocol.h"
#include "POWERMGNT.h"
#include "hwTimer.h"
#include "logging.h"
#include "devButton.h"

#include <BleGamepad.h>

// Minimum time between raw channel notifications. Handsets can send channels at up to 1000Hz, which is more than can be
// sent at the 15ms connection interval used by phones, and would only queue up stale data.
#define BLE_RAW_MIN_INTERVAL_US 8000

static BleGamepad *bleGamepad = nullptr;
static NimBLECharacteristic *rawChannels = nullptr;

class RawChannelsCallbacks : public NimBLECharacteristicCallbacks
{
    void onSubscribe(NimBLECharacteristic *characteristic, NimBLEConnInfo &connInfo, uint16_t subValue) override
    {
        // The interval requested for HID is rejected by iOS for other services, where the lowest it accepts is 15ms
        if (subValue != 0)
        {
            NimBLEDevice::getServer()->updateConnParams(connInfo.getConnHandle(), 12, 12, 0, 400);
        }
    }
};

/**
 * HID joystick with the raw channels service added to it, see devBLE.h
 */
class Joystick : public BleGamepad
{
public:
    using BleGamepad::BleGamepad;

protected:
    // Called after the HID services are created, before advertising is started
    void onStarted(NimBLEServer *server) override
    {
        NimBLEService *service = server->createService(BLE_RAW_CHANNELS_SERVICE_UUID);
        NimBLECharacteristic *channels = service->createCharacteristic(BLE_RAW_CHANNELS_UUID, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY);
        channels->setCallbacks(new RawChannelsCallbacks());
        rawChannels = channels;

        // There's no space for the name in the advertisement with the 128-bit UUID, so it goes in the scan response
        NimBLEAdvertising *advertising = server->getAdvertising();
        advertising->enableScanResponse(true);
        advertising->addServiceUUID(BLE_RAW_CHANNELS_SERVICE_UUID);
    }
};

static void updateRawChannels()
{
    static uint32_t lastUpdate;
    const uint32_t now = micros();
    if (rawChannels == nullptr || now - lastUpdate < BLE_RAW_MIN_INTERVAL_US)
    {
        return;
    }
    lastUpdate = now;

    uint16_t data[CRSF_NUM_CHANNELS];
    for (uint8_t i = 0; i < CRSF_NUM_CHANNELS; i++)
    {
        data[i] = ChannelData[i];
    }
    rawChannels->setValue((const uint8_t *)data, sizeof(data));
    rawChannels->notify(); // only sent to clients that have subscribed
}

void BluetoothJoystickUpdateValues()
{
    // isConnected() is only true for hosts that are paired to the HID joystick, which isn't needed for the raw channels
    updateRawChannels();

    if (bleGamepad->isConnected())
    {
        // map first 8 channels to axis
        int16_t data[8];
        for (uint8_t i = 0; i < 8; i++)
        {
            data[i] = map(ChannelData[i], CRSF_CHANNEL_VALUE_STD_MIN, CRSF_CHANNEL_VALUE_STD_MAX, bleGamepad->configuration.getAxesMin(), bleGamepad->configuration.getAxesMax());
        }
        bleGamepad->setAxes(data[0], data[1], data[4], data[5], data[2], data[3], data[6], data[7]);

        // map other 8 channels to buttons
        for (uint8_t i = 8; i < 16; i++)
        {
            if (ChannelData[i] >= CRSF_CHANNEL_VALUE_2000)
            {
                bleGamepad->press(i - 7);
            }
            else
            {
                bleGamepad->release(i - 7);
            }
        }

        // send BLE report
        bleGamepad->sendReport();
    }
}

void BluetoothJoystickBegin()
{
    // bleGamepad is null if it hasn't been started yet
    if (bleGamepad != nullptr) return;

    DBGLN("Starting BLE Joystick");

    POWERMGNT::setPower(MinPower);
    Radio.End();

    BleGamepadConfiguration gamepadConfig;
    gamepadConfig.setAutoReport(false);
    gamepadConfig.setControllerType(CONTROLLER_TYPE_JOYSTICK); // CONTROLLER_TYPE_JOYSTICK, CONTROLLER_TYPE_GAMEPAD (DEFAULT), CONTROLLER_TYPE_MULTI_AXIS
    gamepadConfig.setWhichAxes(true, true, true, true, true, true, true, true);	// Enable all axes
    gamepadConfig.setButtonCount(8);
    gamepadConfig.setHatSwitchCount(0);

    bleGamepad = new Joystick("ELRS Joystick", "ELRS", 100);
    bleGamepad->setTXPowerLevel(9);
    bleGamepad->begin(&gamepadConfig);

    handset->setRCDataCallback(BluetoothJoystickUpdateValues);
}

static bool initialize()
{
    registerButtonFunction(ACTION_BLE_JOYSTICK, [](){
        setConnectionState(bleJoystick);
    });
    return true;
}

static int timeout()
{
    BluetoothJoystickBegin();
    return DURATION_NEVER;
}

static int event()
{
    if (connectionState == bleJoystick) {
        hwTimer::stop();
        return 200;
    }
    return DURATION_NEVER;
}

device_t BLE_device = {
    .initialize = initialize,
    .start = nullptr,
    .event = event,
    .timeout = timeout,
    .subscribe = EVENT_CONNECTION_CHANGED,
};

#endif
