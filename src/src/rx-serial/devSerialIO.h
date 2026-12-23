#pragma once

#include "targets.h"
#include "device.h"

extern device_t Serial0_device;
#if defined(PLATFORM_ESP32)
extern device_t Serial1_device;
#if defined(HAS_SERIAL3)
extern device_t Serial2_device;
#endif
#endif
extern void sendImmediateRC();
extern void handleSerialIO();
extern void crsfRCFrameAvailable();
extern void crsfRCFrameMissed();
