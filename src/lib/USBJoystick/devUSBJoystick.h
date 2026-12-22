#pragma once

#include "targets.h"

#if defined(USE_USB_JOYSTICK)

#include "device.h"

class Stream;

extern device_t USBJoystick_device;

void rxUSBJoystickFrameAvailable();
Stream *rxUSBJoystickSerial(unsigned long baud);

#endif
