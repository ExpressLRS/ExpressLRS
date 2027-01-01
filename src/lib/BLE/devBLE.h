#pragma once

#include "device.h"

/**
 * Raw channels service
 *
 * The BLE joystick also publishes the RC channels over a custom GATT service, for apps on platforms where the HID joystick
 * isn't usable (iOS and many Android phones). Apps scan for the service UUID, connect without pairing, and subscribe to
 * the channels characteristic. It can be used at the same time as a host that is paired to the HID joystick.
 *
 * Channels characteristic (read, notify):
 *   uint16_t channels[16], little-endian, CRSF channel values (172 = 988us, 992 = 1500us, 1811 = 2012us)
 *
 * The full value needs an ATT MTU of at least 35. Notifications are truncated to the MTU, so a client that is still
 * using the default MTU of 23 only receives the first 10 channels. Clients should use (length / 2) as the channel count.
 * Notifications stop if the handset stops sending channels, it is up to the client to timeout.
 */
#define BLE_RAW_CHANNELS_SERVICE_UUID   "e66f3048-be0b-4fa3-bee7-a994bb621f75"
#define BLE_RAW_CHANNELS_UUID           "357241c4-e38c-44f2-bf27-a89e79fe5c17"

extern device_t BLE_device;