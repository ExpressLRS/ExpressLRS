#include "devUSBJoystick.h"

#if defined(USE_USB_JOYSTICK)

#include <cstring>
#include <USB.h>
#include <USBCDC.h>
#include <USBHID.h>
#include "OTA.h"
#include "common.h"
#include "config.h"
#include "JoystickMapper.h"

static_assert(USBJoystick::CHANNEL_COUNT == CRSF_NUM_CHANNELS,
              "USB joystick mapper must cover every CRSF channel");

constexpr size_t REPORT_DESCRIPTOR_MAX = 64;
static uint8_t reportDescriptor[REPORT_DESCRIPTOR_MAX];
static uint16_t reportDescriptorLength;

static bool appendDescriptor(const uint8_t *items, size_t length)
{
    if (reportDescriptorLength + length > sizeof(reportDescriptor))
    {
        return false;
    }
    memcpy(reportDescriptor + reportDescriptorLength, items, length);
    reportDescriptorLength += length;
    return true;
}

#define APPEND_DESCRIPTOR(...) \
    do { \
        const uint8_t items[] = { __VA_ARGS__ }; \
        if (!appendDescriptor(items, sizeof(items))) return false; \
    } while (0)

static bool buildReportDescriptor(const USBJoystick::layout_t &layout)
{
    reportDescriptorLength = 0;
    APPEND_DESCRIPTOR(0x05, 0x01, 0x09, 0x04, 0xA1, 0x01,
                      0x85, HID_REPORT_ID_GAMEPAD);

    if (layout.axisCount)
    {
        APPEND_DESCRIPTOR(0x09, 0x01, 0xA1, 0x00);
        for (uint8_t axis = 0; axis < USBJoystick::AXIS_COUNT; axis++)
        {
            if (layout.axisChannel[axis] != USBJoystick::NO_CHANNEL)
            {
                APPEND_DESCRIPTOR(0x09, static_cast<uint8_t>(0x30 + axis));
            }
        }
        APPEND_DESCRIPTOR(0x16, 0x00, 0x80, 0x26, 0xFF, 0x7F,
                          0x75, 0x10, 0x95, layout.axisCount, 0x81, 0x02, 0xC0);
    }

    if (layout.buttonCount)
    {
        APPEND_DESCRIPTOR(0x05, 0x09, 0x19, 0x01, 0x29, layout.buttonCount,
                          0x15, 0x00, 0x25, 0x01, 0x75, 0x01,
                          0x95, layout.buttonCount, 0x81, 0x02);
        const uint8_t padding = static_cast<uint8_t>((8 - layout.buttonCount % 8) % 8);
        if (padding)
        {
            APPEND_DESCRIPTOR(0x75, 0x01, 0x95, padding, 0x81, 0x03);
        }
    }

    APPEND_DESCRIPTOR(0xC0);
    return true;
}

#undef APPEND_DESCRIPTOR

static USBCDC USBJoystickSerial(0);

class USBJoystickHID final : public USBHIDDevice
{
public:
    USBJoystickHID()
    {
        USBHID::addDevice(this, reportDescriptorLength);
    }

    uint16_t _onGetDescriptor(uint8_t *buffer) override
    {
        memcpy(buffer, reportDescriptor, reportDescriptorLength);
        return reportDescriptorLength;
    }

    void begin()
    {
        hid.begin();
    }

    bool ready()
    {
        return hid.ready();
    }

    bool send(const uint8_t *report, size_t length)
    {
        return hid.SendReport(HID_REPORT_ID_GAMEPAD, report, length, 1);
    }

private:
    USBHID hid;
};

static USBJoystickHID *joystick = nullptr;
static volatile bool framePending = false;
static USBJoystick::layout_t layout {};
static uint32_t lastChannels[USBJoystick::CHANNEL_COUNT] {};
static uint8_t lastReport[USBJoystick::MAX_REPORT_LENGTH] {};
static bool hasLastReport = false;
static bool reportPending = false;
static bool usbWasReady = false;

void rxUSBJoystickFrameAvailable()
{
    framePending = true;
}

Stream *rxUSBJoystickSerial(unsigned long baud)
{
    USBJoystickSerial.begin(baud);
    return &USBJoystickSerial;
}

static bool initialize()
{
    uint16_t mappings[USBJoystick::CHANNEL_COUNT];
    for (uint8_t channel = 0; channel < USBJoystick::CHANNEL_COUNT; channel++)
    {
        mappings[channel] = config.GetUSBJoystickChannelRaw(channel);
    }

    if (!USBJoystick::buildLayout(mappings, layout) || !buildReportDescriptor(layout))
    {
        return false;
    }

    static USBJoystickHID joystickStorage;
    joystick = &joystickStorage;
    USB.productName("ExpressLRS USB Joystick");
    USB.manufacturerName("ExpressLRS");
    // The board PID 0x1001 has a Windows driver matching MI_00 as USB Serial/JTAG.
    USB.PID(0x0001);
    USBJoystickSerial.begin();
    joystick->begin();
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
    if (framePending)
    {
        framePending = false;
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

    if (updateReport && (!hasLastReport ||
        USBJoystick::channelsChanged(channels, lastChannels, layout)) &&
        USBJoystick::mapChannels(channels, layout, lastReport, layout.reportLength))
    {
        memcpy(lastChannels, channels, sizeof(lastChannels));
        hasLastReport = true;
        reportPending = true;
    }

    const bool usbReady = joystick->ready();
    if (usbReady && hasLastReport && (reportPending || !usbWasReady))
    {
        reportPending = !joystick->send(lastReport, layout.reportLength);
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
