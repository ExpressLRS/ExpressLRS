#pragma once

#include "device.h"

extern device_t WIFI_device;

extern volatile bool wifiModeActive;

void stopRadioForWifi();
