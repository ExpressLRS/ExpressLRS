#pragma once

#include "targets.h"

#if defined(RX_USB_JOYSTICK)

#include "device.h"

class Stream;

extern device_t USBJoystick_device;

void rxUSBJoystickFrameAvailable();
void rxUSBJoystickSerialBegin(unsigned long baud);
Stream *rxUSBJoystickSerial();

#endif
