#include "devUSBJoystick.h"

#if defined(RX_USB_JOYSTICK)

#include <cstring>
#include <USB.h>
#include <USBCDC.h>
#include <USBHID.h>
#include "OTA.h"
#include "common.h"
#include "JoystickMapper.h"

static_assert(USBJoystick::CHANNEL_COUNT == CRSF_NUM_CHANNELS,
              "USB joystick mapper must cover every CRSF channel");

static const uint8_t reportDescriptor[] = {
    0x05, 0x01,                         // Usage Page (Generic Desktop)
    0x09, 0x04,                         // Usage (Joystick)
    0xA1, 0x01,                         // Collection (Application)
    0x85, HID_REPORT_ID_GAMEPAD,        // Report ID
    0x09, 0x01,                         // Usage (Pointer)
    0xA1, 0x00,                         // Collection (Physical)
    0x09, 0x30,                         // X
    0x09, 0x31,                         // Y
    0x09, 0x32,                         // Z
    0x09, 0x33,                         // Rx
    0x09, 0x34,                         // Ry
    0x09, 0x35,                         // Rz
    0x09, 0x36,                         // Slider
    0x09, 0x37,                         // Dial
    0x16, 0x00, 0x80,                   // Logical Minimum (-32768)
    0x26, 0xFF, 0x7F,                   // Logical Maximum (32767)
    0x75, 0x10,                         // Report Size (16)
    0x95, USBJoystick::AXIS_COUNT,       // Report Count
    0x81, 0x02,                         // Input (Data, Variable, Absolute)
    0xC0,                               // End Collection
    0x05, 0x09,                         // Usage Page (Button)
    0x19, 0x01,                         // Usage Minimum (Button 1)
    0x29, USBJoystick::BUTTON_COUNT,     // Usage Maximum
    0x15, 0x00,                         // Logical Minimum (0)
    0x25, 0x01,                         // Logical Maximum (1)
    0x75, 0x01,                         // Report Size (1)
    0x95, USBJoystick::BUTTON_COUNT,     // Report Count
    0x81, 0x02,                         // Input (Data, Variable, Absolute)
    0xC0,                               // End Collection
};

static USBCDC USBJoystickSerial(0);

class USBJoystickHID final : public USBHIDDevice
{
public:
    USBJoystickHID()
    {
        USBHID::addDevice(this, sizeof(reportDescriptor));
    }

    uint16_t _onGetDescriptor(uint8_t *buffer) override
    {
        memcpy(buffer, reportDescriptor, sizeof(reportDescriptor));
        return sizeof(reportDescriptor);
    }

    void begin()
    {
        hid.begin();
    }

    bool ready()
    {
        return hid.ready();
    }

    bool send(const USBJoystick::report_t &report)
    {
        return hid.SendReport(HID_REPORT_ID_GAMEPAD, &report, sizeof(report), 1);
    }

private:
    USBHID hid;
};

static USBJoystickHID joystick;
static volatile bool frameAvailable = false;
static USBJoystick::report_t lastReport {};
static bool hasLastReport = false;
static bool reportPending = false;
static bool usbWasReady = false;

void rxUSBJoystickFrameAvailable()
{
    frameAvailable = true;
}

void rxUSBJoystickSerialBegin(unsigned long baud)
{
    USBJoystickSerial.begin(baud);
}

Stream *rxUSBJoystickSerial()
{
    return &USBJoystickSerial;
}

static bool initialize()
{
    USB.productName("ExpressLRS USB Joystick");
    USB.manufacturerName("ExpressLRS");
    USBJoystickSerial.begin();
    joystick.begin();
    return USB.begin();
}

static int start()
{
    return 1;
}

static int timeout()
{
    uint32_t channels[USBJoystick::CHANNEL_COUNT];
    bool updateReport = false;

    noInterrupts();
    if (frameAvailable)
    {
        frameAvailable = false;
        updateReport = connectionState == connected &&
                       connectionHasModelMatch &&
                       teamraceHasModelMatch &&
                       OtaIsChannelDataComplete(ChannelData);
        if (updateReport)
        {
            memcpy(channels, ChannelData, sizeof(channels));
        }
    }
    interrupts();

    if (updateReport)
    {
        USBJoystick::report_t report {};
        if (USBJoystick::mapChannels(channels, report))
        {
            lastReport = report;
            hasLastReport = true;
            reportPending = true;
        }
    }

    const bool usbReady = joystick.ready();
    if (usbReady && hasLastReport && (reportPending || !usbWasReady))
    {
        reportPending = !joystick.send(lastReport);
    }
    usbWasReady = usbReady;

    return 1;
}

device_t USBJoystick_device = {
    .initialize = initialize,
    .start = start,
    .event = nullptr,
    .timeout = timeout,
    .subscribe = 0,
};

#endif
